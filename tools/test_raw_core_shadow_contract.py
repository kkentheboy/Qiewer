from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
worker = (ROOT / "src/raw_worker.cpp").read_text(encoding="utf-8")
adapter = (ROOT / "src/raw_core/raw_core_libraw_adapter.cpp").read_text(encoding="utf-8")
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

required = {
    "shadow header": '#include "raw_core/raw_core_libraw_adapter.h"' in worker,
    "old process retained": "error = api.process(raw);" in worker,
    "old bitmap retained": "WriteLibRawBitmap(outputPath, *image)" in worker,
    "shadow env opt-in": 'QIEWER_RAW_CORE_SHADOW' in adapter,
    "new core source compiled": "src/raw_core/raw_core.cpp" in cmake,
    "adapter source compiled": "src/raw_core/raw_core_libraw_adapter.cpp" in cmake,
    "unit test registered": "QiewerRawCoreTests" in cmake,
}
for name, ok in required.items():
    if not ok:
        raise SystemExit(f"FAIL {name}")

unpack = worker.index("if (error == 0) error = api.unpack(raw);")
shadow = worker.index("rawcore::RunRawCoreShadow(raw, rawCoreShadow);")
process = worker.index("error = api.process(raw);")
complete = worker.index("rawcore::CompleteRawCoreShadow(")
write = worker.index("WriteLibRawBitmap(outputPath, *image)")
if not (unpack < shadow < process):
    raise SystemExit("FAIL shadow must run after unpack and before legacy process")
if not (process < complete < write):
    raise SystemExit("FAIL comparison must observe legacy result without replacing production bitmap")
if "DecodeWicRawFullToFile(source, output)" not in worker:
    raise SystemExit("FAIL WIC fallback was removed")
print("PASS PR05 RAW shadow production-isolation contract")
