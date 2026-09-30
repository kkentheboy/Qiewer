from __future__ import annotations

import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ROOT / "src" / "raw_core" / "raw_core_cuda_kernel.inc"
HEADER = ROOT / "src" / "raw_core" / "raw_core_cuda_fatbin.h"
CMAKE = ROOT / "CMakeLists.txt"


def generate_fatbin(nvcc: str) -> bytes:
    with tempfile.TemporaryDirectory(prefix="qiewer-pr06b-") as tmp:
        output = Path(tmp) / "raw_core_cuda.fatbin"
        command = [
            nvcc,
            "-fatbin",
            "-x",
            "cu",
            "-std=c++17",
            "-O3",
            "-Wno-deprecated-gpu-targets",
            "-gencode=arch=compute_75,code=sm_75",
            "-gencode=arch=compute_86,code=sm_86",
            "-gencode=arch=compute_89,code=sm_89",
            "-gencode=arch=compute_89,code=compute_89",
            str(KERNEL),
            "-o",
            str(output),
        ]
        subprocess.run(command, cwd=ROOT, check=True)
        data = output.read_bytes()
        if len(data) < 256:
            raise SystemExit(f"generated CUDA fatbin is unexpectedly small: {len(data)} bytes")
        return data


def render_header(data: bytes) -> str:
    source_sha = hashlib.sha256(KERNEL.read_bytes()).hexdigest()
    rows = []
    for start in range(0, len(data), 16):
        chunk = data[start : start + 16]
        rows.append("    " + ", ".join(f"0x{value:02x}" for value in chunk) + ",")
    body = "\n".join(rows)
    return f'''#pragma once

#include <cstddef>

namespace fasticc::rawcore::cuda_embedded {{

// Generated from raw_core_cuda_kernel.inc by tools/pr06b_prepare_candidate.py.
// The product loads this image through the NVIDIA Driver API; cudart is not a
// shipping dependency.
inline constexpr unsigned char kRawCudaFatbin[] = {{
{body}
}};
inline constexpr std::size_t kRawCudaFatbinSize = sizeof(kRawCudaFatbin);
inline constexpr const char* kRawCudaKernelSourceSha256 = "{source_sha}";

}}  // namespace fasticc::rawcore::cuda_embedded
'''


def patch_cmake(text: str) -> str:
    if "QiewerRawCudaDriverTests" in text:
        return text
    marker = "add_test(NAME QiewerRawCoreTests COMMAND QiewerRawCoreTests)\n"
    if marker not in text:
        raise SystemExit("QiewerRawCoreTests CMake anchor not found")
    block = r'''

if(WIN32)
    add_executable(QiewerRawCudaDriverTests
        tools/tests/test_raw_cuda_driver.cpp
        src/raw_core/raw_core.cpp
    )
    target_compile_features(QiewerRawCudaDriverTests PRIVATE cxx_std_17)
    target_include_directories(QiewerRawCudaDriverTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerRawCudaDriverTests PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    if(MSVC)
        set_property(TARGET QiewerRawCudaDriverTests PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerRawCudaDriverTests PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    add_test(NAME QiewerRawCudaDriverTests COMMAND QiewerRawCudaDriverTests)
endif()
'''
    return text.replace(marker, marker + block, 1)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--nvcc", default="nvcc")
    args = parser.parse_args()

    data = generate_fatbin(args.nvcc)
    header_text = render_header(data)
    cmake_text = patch_cmake(CMAKE.read_text(encoding="utf-8-sig"))

    HEADER.write_text(header_text, encoding="utf-8", newline="\n")
    CMAKE.write_text(cmake_text, encoding="utf-8", newline="\n")

    if "PLACEHOLDER" in HEADER.read_text(encoding="utf-8"):
        raise SystemExit("CUDA fatbin placeholder remained after generation")
    print(f"QIEWER_PR06B_FATBIN_BYTES={len(data)}")
    print(f"QIEWER_PR06B_KERNEL_SHA256={hashlib.sha256(KERNEL.read_bytes()).hexdigest()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
