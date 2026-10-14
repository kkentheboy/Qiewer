#!/usr/bin/env python3
"""Keep the Release aggregate aligned with CTest native executable tests."""

from __future__ import annotations

from pathlib import Path
import re
import sys

import subprocess


ROOT = Path(__file__).resolve().parents[1]
CMAKE = ROOT / "CMakeLists.txt"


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


def main() -> int:
    source = CMAKE.read_text(encoding="utf-8-sig")
    cpp_targets = targets_in(cmake_set_block(source, "QIEWER_CPP_TEST_TARGETS"))
    candidate_block = cmake_set_block(source, "QIEWER_RELEASE_VALIDATION_TARGET_CANDIDATES")
    release_targets = targets_in(candidate_block.replace("${QIEWER_CPP_TEST_TARGETS}", " ")) | cpp_targets
    missing = sorted(native_ctest_targets(source) - release_targets)
    if missing:
        print("FAIL: Release validation aggregate misses:")
        for target in missing:
            print(f"  {target}")
        return 1
    subprocess.run([sys.executable, str(ROOT / "tools/test_release_cleanup_safety_contract.py")],
                   check=True, cwd=ROOT)
    print("RELEASE VALIDATION TARGET COVERAGE: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
