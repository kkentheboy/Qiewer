import hashlib
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
raw_h = (ROOT / "src/raw_core/raw_core.h").read_text(encoding="utf-8-sig")
raw_cpp = (ROOT / "src/raw_core/raw_core.cpp").read_text(encoding="utf-8-sig")
adapter = (ROOT / "src/raw_core/raw_core_libraw_adapter.cpp").read_text(encoding="utf-8-sig")
driver = (ROOT / "src/raw_core/raw_core_cuda_driver.h").read_text(encoding="utf-8-sig")
surface = (ROOT / "src/raw_core/raw_core_surface.h").read_text(encoding="utf-8-sig")
fatbin = (ROOT / "src/raw_core/raw_core_cuda_fatbin.h").read_text(encoding="utf-8-sig")
kernel_path = ROOT / "src/raw_core/raw_core_cuda_kernel.inc"
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8-sig")

required = {
    "prepared CPU seam": "RawPreparedFrame" in raw_h and "PrepareReference" in raw_h and "ProcessPreparedReference" in raw_h,
    "CPU golden delegates through prepared seam": "PrepareReference(frame, &prepared" in raw_cpp and "ProcessPreparedReference(prepared" in raw_cpp,
    "CUDA production attempt": "cuda_backend::ProcessPrepared(" in adapter,
    "CPU fallback retained": 'backend = "cpu_fallback"' in adapter and "ProcessPreparedReference(prepared" in adapter,
    "legacy LibRaw rollback retained": "QIEWER_RAW_CORE_LEGACY" in adapter,
    "explicit CPU rollback retained": "QIEWER_RAW_CORE_CPU" in adapter,
    "CUDA fault fallback retained": "QIEWER_RAW_CORE_CUDA_FAULT" in adapter,
    "single upload/download metrics": "uploadCount" in driver and "downloadCount" in driver,
    "workspace soft budget": "ComputeBudget" in driver and "ResourceBudget soft limit" in driver,
    "Driver API dynamic boundary": 'LoadLibraryW(L"nvcuda.dll")' in driver,
    "complete Driver API gate": "bool ready = false;" in driver and "ready = true;" in driver and "if (!api.ready)" in driver,
    "no cudart link dependency": "cudart" not in cmake.lower(),
    "embedded fatbin generated": "PLACEHOLDER" not in fatbin and "kRawCudaKernelSourceSha256" in fatbin,
    "working float surface": "SampleType::Float32" in surface and "ChannelLayout::RGB" in surface,
    "working scene-linear surface": "ColorState::Working" in surface and "ColorEncoding::SceneLinear" in surface,
    "direct CUDA test registered": "QiewerRawCudaDriverTests" in cmake,
    "old production fallback remains": "error = api.process(raw);" in (ROOT / "src/raw_worker.cpp").read_text(encoding="utf-8-sig"),
}
for name, ok in required.items():
    if not ok:
        raise SystemExit(f"FAIL {name}")

if driver.count("api.memcpyHtoD(") != 1 or driver.count("api.memcpyDtoH(") != 1:
    raise SystemExit("FAIL PR06B must keep exactly one image HtoD and one image DtoH transfer")

if "tiled" in driver.lower():
    raise SystemExit("FAIL PR06B FullFrame backend must not introduce a tiled CUDA path")

sha_match = re.search(r'kRawCudaKernelSourceSha256\s*=\s*"([0-9a-f]{64})"', fatbin)
actual_kernel_sha = hashlib.sha256(kernel_path.read_bytes()).hexdigest()
if not sha_match or sha_match.group(1) != actual_kernel_sha:
    raise SystemExit(
        f"FAIL embedded CUDA kernel source SHA is stale: expected {actual_kernel_sha}, "
        f"found {sha_match.group(1) if sha_match else 'missing'}"
    )

for forbidden in ("class RawScheduler", "class RawCache", "class RawDocument", "class RawColorOwner"):
    if forbidden in driver or forbidden in adapter:
        raise SystemExit(f"FAIL second authority introduced: {forbidden}")

print("PASS PR06B CUDA FullFrame / CPU golden / ImageSurface ownership contract")
