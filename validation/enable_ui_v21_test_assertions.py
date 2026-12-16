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
MARKER = "# UI v2.1 validation overlay: keep assert-based regression tests active."


def main() -> int:
    for source in ASSERT_SOURCES:
        data = Path(source).read_bytes()
        if b"assert(" not in data:
            raise RuntimeError(f"expected assert-based regression coverage in {source}")

    cmake_path = Path("CMakeLists.txt")
    data = cmake_path.read_bytes()
    text = data.decode("utf-8")
    if MARKER in text:
        raise RuntimeError("test assertion overlay was already applied")
    for target in TARGETS:
        if f"add_executable({target}" not in text:
            raise RuntimeError(f"missing CMake test executable: {target}")

    newline = b"\r\n" if data.count(b"\r\n") > data.count(b"\n") // 2 else b"\n"
    block = (
        MARKER + "\n"
        "if(BUILD_TESTING)\n"
        "    if(MSVC)\n"
        + "".join(f"        target_compile_options({target} PRIVATE /UNDEBUG)\n" for target in TARGETS)
        + "    else()\n"
        + "".join(f"        target_compile_options({target} PRIVATE -UNDEBUG)\n" for target in TARGETS)
        + "    endif()\n"
        "endif()\n"
    ).encode("utf-8").replace(b"\n", newline)
    cmake_path.write_bytes(data.rstrip(b"\r\n") + newline + newline + block)
    print("assertions_enabled_for=" + ",".join(TARGETS))
    print("release_assert_policy=/UNDEBUG,-UNDEBUG")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
