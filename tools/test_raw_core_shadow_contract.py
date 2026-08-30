from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parents[1]
worker = (ROOT / "src/raw_worker.cpp").read_text(encoding="utf-8-sig")
adapter = (ROOT / "src/raw_core/raw_core_libraw_adapter.cpp").read_text(encoding="utf-8-sig")
header = (ROOT / "src/raw_core/raw_core_libraw_adapter.h").read_text(encoding="utf-8-sig")
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8-sig")

required = {
    "RawCore adapter header": '#include "raw_core/raw_core_libraw_adapter.h"' in worker,
    "production snapshot declared": "RawCoreProductionSnapshot" in header,
    "production route present": "rawcore::RunRawCoreProduction(raw, rawCoreProduction);" in worker,
    "production bitmap adapter present": "rawcore::WriteRawCoreLegacyBitmap(outputPath, rawCoreProduction.result)" in worker,
    "single rollback flag present": "QIEWER_RAW_CORE_LEGACY" in adapter,
    "fault injection present": "QIEWER_RAW_CORE_FAULT" in adapter,
    "old process retained as fallback": "error = api.process(raw);" in worker,
    "old bitmap retained as fallback": "WriteLibRawBitmap(outputPath, *image)" in worker,
    "shadow diagnostic retained": "rawcore::RunRawCoreShadow(raw, rawCoreShadow);" in worker,
    "shadow env retained": "QIEWER_RAW_CORE_SHADOW" in adapter,
    "new core source compiled": "src/raw_core/raw_core.cpp" in cmake,
    "adapter source compiled": "src/raw_core/raw_core_libraw_adapter.cpp" in cmake,
    "unit test registered": "QiewerRawCoreTests" in cmake,
}
for name, ok in required.items():
    if not ok:
        raise SystemExit(f"FAIL {name}")

unpack = worker.index("if (error == 0) error = api.unpack(raw);")
shadow = worker.index("rawcore::RunRawCoreShadow(raw, rawCoreShadow);")
production = worker.index("rawcore::RunRawCoreProduction(raw, rawCoreProduction);")
production_write = worker.index("rawcore::WriteRawCoreLegacyBitmap(outputPath, rawCoreProduction.result)")
legacy_process = worker.index("error = api.process(raw);")
legacy_bitmap = worker.index("WriteLibRawBitmap(outputPath, *image)")

if not (unpack < shadow < production < production_write < legacy_process < legacy_bitmap):
    raise SystemExit("FAIL PR06 route order must be unpack -> optional Shadow -> RawCore production -> legacy fallback")

route_guard = "if (error == 0 && !rawCoreShadowEnabled && !rawcore::IsRawCoreLegacyForced())"
if route_guard not in worker:
    raise SystemExit("FAIL PR06 default production / forced legacy routing guard missing")

production_success = worker.index("return S_OK;", production_write)
if not (production_write < production_success < legacy_process):
    raise SystemExit("FAIL supported RawCore success must return before legacy process")

if "DecodeWicRawFullToFile(source, output)" not in worker:
    raise SystemExit("FAIL WIC fallback was removed")

if "pattern black level requires legacy fallback" not in adapter:
    raise SystemExit("FAIL unsupported black-pattern metadata is not routed conservatively")

print("PASS PR06 RAW production-authority / rollback / fallback contract")
runpy.run_path(str(ROOT / "tools/test_pr06b_cuda_contract.py"), run_name="__main__")
