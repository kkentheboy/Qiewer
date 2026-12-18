from pathlib import Path
import runpy

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
worker = (ROOT / "src/raw_worker.cpp").read_text(encoding="utf-8-sig")
main = read_viewer_app_main_body(ROOT)
adapter = (ROOT / "src/raw_core/raw_core_libraw_adapter.cpp").read_text(encoding="utf-8-sig")
header = (ROOT / "src/raw_core/raw_core_libraw_adapter.h").read_text(encoding="utf-8-sig")
core_header = (ROOT / "src/raw_core/raw_core.h").read_text(encoding="utf-8-sig")
wb_header = (ROOT / "src/raw_white_balance.h").read_text(encoding="utf-8-sig")
orientation_header = (ROOT / "src/raw_orientation.h").read_text(encoding="utf-8-sig")
raw_worker_header = (ROOT / "src/raw_worker.h").read_text(encoding="utf-8-sig")
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8-sig")

required = {
    "RawCore adapter header": '#include "raw_core/raw_core_libraw_adapter.h"' in worker,
    "production snapshot declared": "RawCoreProductionSnapshot" in header,
    "production route present": "rawcore::RunRawCoreProduction(raw, rawCoreProduction);" in worker,
    "production bitmap adapter present": "rawcore::WriteRawCoreLegacyBitmap(" in worker and "sourceOrientation" in worker,
    "single rollback flag present": "QIEWER_RAW_CORE_LEGACY" in adapter,
    "fault injection present": "QIEWER_RAW_CORE_FAULT" in adapter,
    "old process retained as fallback": "error = api.process(raw);" in worker,
    "old bitmap retained as fallback": "WriteLibRawBitmap(outputPath, *image, 1u)" in worker,
    "shadow diagnostic retained": "rawcore::RunRawCoreShadow(raw, rawCoreShadow);" in worker,
    "shadow env retained": "QIEWER_RAW_CORE_SHADOW" in adapter,
    "new core source compiled": "src/raw_core/raw_core.cpp" in cmake,
    "adapter source compiled": "src/raw_core/raw_core_libraw_adapter.cpp" in cmake,
    "unit test registered": "QiewerRawCoreTests" in cmake,
    "RAW preview cache revision": "constexpr std::uint32_t kCacheVersion = 8;" in worker,
    "shared RAW WB normalization": "ResolveRawWhiteBalance" in adapter and "NormalizeCameraWhiteBalance" in worker and "multipliers[3] = multipliers[1]" in wb_header,
    "RawCore invalid output status": "InvalidOutput" in core_header and "ValidateRawCoreResult" in core_header,
    "RAW orientation normalization": "OrientedRawDimensions" in orientation_header and "MapOrientedRawPixelToSource" in orientation_header,
    "LibRaw orientation authority": "LibRawSourceOrientation" in header and
        "const UINT sourceOrientation = rawcore::LibRawSourceOrientation(raw);" in worker,
    "legacy output avoids double orientation": "dcraw_make_mem_image is an output-stage API" in worker and
        "WriteLibRawBitmap(outputPath, *image, 1u)" in worker,
    "Full RawCore production is profile-gated": "profile == LibRawRenderProfile::Full" in worker and
        "BoundedColorDraft" in worker,
    "Draft retains LibRaw half-size path": "raw->params.half_size = 1;" in worker,
    "ARW visual safety fallback": "PreferLegacyLibRawProductionForSource" in worker and
        'L".arw"' in worker and "!preferLegacyProduction" in worker,
    "JPEG parser rejects invalid marker bytes": "if (marker == 0x00 || marker == 0xFF) return false;" in worker,
    "JPEG candidates require dimensions": "candidate.width == 0u || candidate.height == 0u" in worker,
    "ORF reports embedded preview edge": "UINT* actualEdge = nullptr" in raw_worker_header,
    "ORF main viewport rejects undersized embedded preview": "!orfPath || embeddedPreviewEdge >= requestedEdge" in main,
    "RAW transient failure kinds": all(token in main for token in (
        "TransientTimeout", "TransientProcessFailure", "TransientOutputFailure", "StableUnsupported")),
    "RAW transient failure backoff bounded": "kTransientBackoffMs = 1500ull" in main,
    "RAW failure TTL classified": "RawFailureTtlMs(it->second.kind)" in main,
    "RAW timeout classified transient": "failureKind = RawFailureKind::TransientTimeout" in main,
    "RAW output decode classified transient": "RawFailureKind::TransientOutputFailure" in main,
    "preview worker classifies process/output failures": all(token in worker for token in (
        "RawWorkerFailureKind::ProcessFailure", "RawWorkerFailureKind::OutputFailure")),
    "legacy persistent RAW failures not trusted": "ReadPersistentFailure" not in worker and
        "WritePersistentFailure" not in worker and
        "legacyPersistentFailure" in worker,
    "RAW preview diagnostics include sizing and timing": all(token in main for token in (
        'L" fileBytes="', 'L" embedded="', 'L" elapsedMs="', 'L" timeout="')),
}
for name, ok in required.items():
    if not ok:
        raise SystemExit(f"FAIL {name}")

unpack = worker.index("if (error == 0) error = api.unpack(raw);")
shadow = worker.index("rawcore::RunRawCoreShadow(raw, rawCoreShadow);")
production = worker.index("rawcore::RunRawCoreProduction(raw, rawCoreProduction);")
production_write = worker.index("rawcore::WriteRawCoreLegacyBitmap(")
legacy_process = worker.index("error = api.process(raw);")
legacy_bitmap = worker.index("WriteLibRawBitmap(outputPath, *image, 1u)")

if not (unpack < shadow < production < production_write < legacy_process < legacy_bitmap):
    raise SystemExit("FAIL PR06 route order must be unpack -> optional Shadow -> RawCore production -> legacy fallback")

route_guard = "if (error == 0 && profile == LibRawRenderProfile::Full &&\n        !rawCoreShadowEnabled && !rawcore::IsRawCoreLegacyForced() &&"
if route_guard not in worker or "!preferLegacyProduction)" not in worker:
    raise SystemExit("FAIL PR06 default production / forced legacy routing guard missing")

production_success = worker.index("return S_OK;", production_write)
if not (production_write < production_success < legacy_process):
    raise SystemExit("FAIL supported RawCore success must return before legacy process")

if "DecodeWicRawFullToFile(source, output)" not in worker:
    raise SystemExit("FAIL WIC fallback was removed")

preview_block_start = worker.index("} else {\n        std::vector<BYTE> embeddedPreview;")
preview_block_end = worker.index("        (void)allowShell;", preview_block_start)
preview_fallback = worker[preview_block_start:preview_block_end]
full_helper_start = worker.index("const auto decodeFullRaster = [&]() -> HRESULT")
full_helper_end = worker.index("    bool ok = false;", full_helper_start)
full_helper = worker[full_helper_start:full_helper_end]
if not ("DecodeLibRawFullToFile(source, output)" in full_helper and
        "DecodeWicRawFullToFile(source, output)" in full_helper and
        'L"RAW_FULL"' in full_helper):
    raise SystemExit("FAIL shared RAW full helper lost LibRaw/WIC fallback or latency diagnostics")
if not ("ExtractEmbeddedJpegToBytes(source, embeddedPreview, edge, {}, &embeddedPreviewEdge)" in preview_fallback and
        "fullResolutionHr = decodeFullRaster();" in preview_fallback and
        "ExtractShellThumbnailToBytes" not in preview_fallback):
    raise SystemExit("FAIL RAW preview worker must use embedded JPEG then clean LibRaw/WIC without Shell fallback")

for snippet, label in (
    ("ParseJpegCandidate(bytes, length, absolute, candidateLength, candidate, shouldCancel)", "structured IFD JPEG candidate validation"),
    ("ParseJpegCandidate(bytes, length, position, available, candidate, shouldCancel)", "scanned JPEG candidate validation"),
):
    if snippet not in worker:
        raise SystemExit(f"FAIL missing {label}")

if "pattern black level requires legacy fallback" not in adapter:
    raise SystemExit("FAIL unsupported black-pattern metadata is not routed conservatively")

print("PASS PR06 RAW production-authority / rollback / fallback contract")
runpy.run_path(str(ROOT / "tools/test_pr06b_cuda_contract.py"), run_name="__main__")
