#!/usr/bin/env python3
"""Keep assert-based UI v2.1 C++ tests active in Release validation builds."""
from pathlib import Path

TARGETS = (
    "QiewerImageCacheRuntimeTests",
    "QiewerCompareSessionRuntimeTests",
    "QiewerImageCacheMissingMarkerTests",
    "QiewerOverlayPlacementTests",
)
ASSERT_SOURCES = (
    "tools/tests/test_image_cache_runtime.cpp",
    "tools/tests/test_compare_session_runtime.cpp",
    "tools/tests/test_image_cache_missing_marker.cpp",
    "tools/tests/test_overlay_placement.cpp",
)


def replace_once(data: bytes, old: bytes, new: bytes, label: str) -> bytes:
    count = data.count(old)
    if count != 1:
        raise RuntimeError(f"expected exactly one {label} entry, found {count}")
    return data.replace(old, new, 1)


def main() -> int:
    for source in ASSERT_SOURCES:
        data = Path(source).read_bytes()
        if b"assert(" not in data:
            raise RuntimeError(f"expected assert-based regression coverage in {source}")

    cmake_path = Path("CMakeLists.txt")
    data = cmake_path.read_bytes()
    for target in TARGETS:
        msvc = (
            f"target_compile_options({target} PRIVATE /W4 /WX /permissive- /utf-8)"
        ).encode("ascii")
        gcc = (
            f"target_compile_options({target} PRIVATE -Wall -Wextra -Wpedantic -Werror)"
        ).encode("ascii")
        data = replace_once(data, msvc, msvc[:-1] + b" /UNDEBUG)", f"{target} MSVC flags")
        data = replace_once(data, gcc, gcc[:-1] + b" -UNDEBUG)", f"{target} non-MSVC flags")

    cmake_path.write_bytes(data)
    print("assertions_enabled_for=" + ",".join(TARGETS))
    print("release_assert_policy=/UNDEBUG,-UNDEBUG")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
