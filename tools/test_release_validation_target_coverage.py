#!/usr/bin/env python3
"""Check fresh test registration, Release target coverage, and VS Code routing."""

from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys

import subprocess


ROOT = Path(__file__).resolve().parents[1]
CMAKE = ROOT / "CMakeLists.txt"
VSCODE_BUILD = ROOT / "tools/vscode_build.bat"
WINDOWS_GATE = ROOT / ".github/workflows/qiewer-windows-gate.yml"
RELEASE_CORE = ROOT / "build_release_core.bat"

DEFAULT_TESTING_OPTION = re.compile(
    r'\boption\s*\(\s*BUILD_TESTING\s+"[^"\r\n]*"\s+ON\s*\)',
    re.IGNORECASE,
)
BUILD_TESTING_TESTS = {
    "QiewerReleaseValidationTargetCoverageContract",
    "QiewerPackSourceContentContract",
    "QiewerArchitectureContracts",
}


def cmake_set_block(source: str, variable: str) -> str:
    match = re.search(rf"\bset\s*\(\s*{re.escape(variable)}\b", source, re.IGNORECASE)
    if not match:
        raise AssertionError(f"CMake variable {variable} is missing")
    depth = 0
    for index in range(match.start(), len(source)):
        if source[index] == "(":
            depth += 1
        elif source[index] == ")":
            depth -= 1
            if depth == 0:
                return source[match.end():index]
    raise AssertionError(f"CMake variable {variable} has no closing parenthesis")


def targets_in(block: str) -> set[str]:
    return set(re.findall(r"\bQiewer[A-Za-z0-9_]+\b", block))


def native_ctest_targets(source: str) -> set[str]:
    pattern = re.compile(
        r"add_test\s*\(\s*NAME\s+([A-Za-z0-9_]+)\s+COMMAND\s+([A-Za-z0-9_]+)",
        re.IGNORECASE,
    )
    return {
        name
        for name, command in pattern.findall(source)
        if name == command
    }


def guarded_test_names(source: str) -> set[str]:
    condition = r"BUILD_TESTING\s+AND\s+Python3_Interpreter_FOUND"
    start_pattern = re.compile(
        rf"(?im)^\s*if\s*\(\s*{condition}\s*\)\s*$"
    )
    names: set[str] = set()
    for start in start_pattern.finditer(source):
        end = re.search(r"(?im)^\s*endif\s*\(\s*\)\s*$", source[start.end():])
        if not end:
            raise AssertionError("BUILD_TESTING CMake guard has no matching endif()")
        body = source[start.end():start.end() + end.start()]
        names.update(re.findall(r"(?im)^\s*add_test\s*\(\s*NAME\s+([A-Za-z0-9_]+)", body))
    return names


def check_fresh_testing_configuration(source: str) -> None:
    if not DEFAULT_TESTING_OPTION.search(source):
        raise AssertionError(
            "BUILD_TESTING must default ON so a fresh CMake cache registers its guarded tests"
        )
    missing = sorted(BUILD_TESTING_TESTS - guarded_test_names(source))
    if missing:
        raise AssertionError(
            "Fresh BUILD_TESTING configuration would omit guarded CTest registrations: "
            + ", ".join(missing)
        )


def check_vscode_tests_route() -> None:
    script = VSCODE_BUILD.read_text(encoding="utf-8-sig")
    match = re.search(r"(?im)^:do_tests\s*$([\s\S]*?)(?=^:[A-Za-z0-9_]+\s*$|\Z)", script)
    if not match:
        raise AssertionError("tools/vscode_build.bat has no :do_tests route")
    body = match.group(1)
    configure = re.search(r"(?im)^\s*call\s+:configure_if_needed\s*$", body)
    configure_failure = (
        re.search(r"(?im)^\s*if\s+errorlevel\s+1\s+exit\s+/b\s+1\s*$", body[configure.end():])
        if configure
        else None
    )
    validation = re.search(
        r'(?im)^\s*powershell\.exe\s+-NoProfile\s+-ExecutionPolicy\s+Bypass\s+'
        r'-File\s+"tools[\\/]run_validation\.ps1"\s+-Mode\s+Auto\s+'
        r'-BuildDir\s+"%BUILD_DIR%"\s+-Configuration\s+"%CONFIG%"\s*$',
        body,
    )
    if not configure or not configure_failure or not validation or configure.start() > validation.start():
        raise AssertionError(
            "VS Code tests route must configure first, stop on configure failure, and delegate to unified Auto validation"
        )


def check_pr_base_history() -> None:
    workflow = WINDOWS_GATE.read_text(encoding="utf-8-sig")
    fetch = re.search(
        r"(?im)^\s*git\s+fetch\s+--no-tags\s+--unshallow\s+origin\s+"
        r"main:refs/remotes/origin/main\s*$",
        workflow,
    )
    auto = re.search(
        r"(?im)^\s*powershell\s+-NoProfile\s+-ExecutionPolicy\s+Bypass\s+"
        r"-File\s+tools/run_validation\.ps1\s+-Mode\s+Auto\s+"
        r"-BaseRef\s+origin/main\b",
        workflow,
    )
    if not fetch or not auto or fetch.start() > auto.start():
        raise AssertionError(
            "PR Auto validation must fetch complete main history before computing the merge base"
        )


def check_release_core_tests_route() -> None:
    script = RELEASE_CORE.read_text(encoding="utf-8-sig")
    runner = (
        r"(?im)^[ \t]*powershell\.exe[ \t]+-NoProfile[ \t]+-ExecutionPolicy[ \t]+Bypass[ \t]+"
        r"-File[ \t]+tools[\\/]run_validation\.ps1[ \t]+-Mode[ \t]+"
    )
    # Compact changes the console presentation, so either form is the same
    # release validation route.
    output_suffix = r"(?:[ \t]+-Compact)?[ \t]*$"
    preflight = list(re.finditer(runner + r"Preflight" + output_suffix, script))
    full = list(re.finditer(
        runner + r"Full[ \t]+-BuildDir[ \t]+build[ \t]+-Configuration[ \t]+Release[ \t]+"
        r"-PreflightComplete" + output_suffix, script,
    ))
    if len(preflight) != 1 or len(full) != 1 or preflight[0].start() > full[0].start():
        raise AssertionError(
            "Release core must run Preflight once and delegate CTest to unified Full validation"
        )
    if "CTEST_EXE" in script or re.search(r"(?im)^\s*[^\r\n]*ctest(?:\.exe)?[^\r\n]*-LE\s+", script):
        raise AssertionError("Release core must not run a second direct CTest selection")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--static-only",
        action="store_true",
        help="Run static release/cleanup contract checks without spawning BAT cleanup subprocesses.",
    )
    args = parser.parse_args()
    source = CMAKE.read_text(encoding="utf-8-sig")
    check_fresh_testing_configuration(source)
    check_vscode_tests_route()
    check_pr_base_history()
    check_release_core_tests_route()
    cpp_targets = targets_in(cmake_set_block(source, "QIEWER_CPP_TEST_TARGETS"))
    candidate_block = cmake_set_block(source, "QIEWER_RELEASE_VALIDATION_TARGET_CANDIDATES")
    release_targets = targets_in(candidate_block.replace("${QIEWER_CPP_TEST_TARGETS}", " ")) | cpp_targets
    missing = sorted(native_ctest_targets(source) - release_targets)
    if missing:
        print("FAIL: Release validation aggregate misses:")
        for target in missing:
            print(f"  {target}")
        return 1
    # The two hook regressions must be registered before the candidate
    # filtering pass, not appended to a second untracked target list.
    for target in ("QiewerDiagnosticsRetentionTests", "QiewerProductionTestHooksTests"):
        if target not in targets_in(candidate_block):
            raise AssertionError(f"{target} is missing from the authoritative candidate list")
        if source.index(f"add_executable({target}") > source.index("set(QIEWER_RELEASE_VALIDATION_TARGET_CANDIDATES"):
            raise AssertionError(f"{target} must exist before filtering the candidate list")
    smoke = (ROOT / "tools/test_release_production_smoke.ps1").read_text(encoding="utf-8-sig")
    assert "DisposableWindowsProfile" in smoke and "Existing application state detected" in smoke
    for path in (ROOT / "build_release_core.bat", VSCODE_BUILD):
        script = path.read_text(encoding="utf-8-sig")
        assert not re.search(r"(?im)^\s*powershell\.exe[^\n]*test_release_production_smoke\.ps1", script), path
    assert '-SourceDir "!PACKAGE_STAGE!" -DestinationDir "dist"' in VSCODE_BUILD.read_text(encoding="utf-8-sig")
    if args.static_only:
        import importlib.util
        spec = importlib.util.spec_from_file_location(
            "test_release_cleanup_safety_contract",
            ROOT / "tools/test_release_cleanup_safety_contract.py",
        )
        mod = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = mod
        spec.loader.exec_module(mod)
        mod.validate_static_cleanup_contract()
    else:
        subprocess.run([sys.executable, str(ROOT / "tools/test_release_cleanup_safety_contract.py")],
                       check=True, cwd=ROOT)
    print("RELEASE VALIDATION TARGET COVERAGE: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
