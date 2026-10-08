#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8-sig", errors="replace")


def need(ok: bool, message: str) -> None:
    if not ok:
        raise AssertionError(message)


main = read("src/main.cpp")
main_effective = main + read("src/viewer_app_chrome.inc") + read("src/viewer_app_pdf.inc") + read("src/viewer_app_clipboard.inc") + read("src/viewer_app_sequence.inc")
settings = read("src/settings.h") + read("src/settings.cpp") + read("src/settings_persistence.cpp")
raw = read("src/raw_worker.cpp") + read("src/raw_worker.h")
thumb = read("thumbnail/QiewerThumbnail.cpp")
pdf = read("src/pdf_text_search.h") + read("src/pdf_text_search.cpp") + read("src/pdf_session_runtime.h") + read("src/viewer_app_pdf.inc")
ocr = read("src/ocr/ocr_controller.h") + read("src/ocr/ocr_controller.cpp")
preview = read("external/QiewerAdvancedPreview/preview/src/preview_renderer.cpp") + read("external/QiewerAdvancedPreview/preview/include/qiewer_preview/preview_renderer.h")
cmake = read("CMakeLists.txt")
clipboard = read("src/viewer_app_clipboard.inc")

# Gate 0 / Maintenance 1 / RAW
need("SOURCE_PROVENANCE" in read("tools/test_source_provenance_contract.py") or "SourceProvenance" in cmake, "source provenance gate missing")
need("RawFailureKind" in main and "TransientTimeout" in main and "kTransientBackoffMs" in main, "RAW classified transient failure policy missing")
need("SelectRawForegroundTimeoutMs" in main and "kRawForegroundTimeoutCapMs = 8000" in (ROOT / "src/runtime_tuning.h").read_text(encoding="utf-8"), "RAW bounded adaptive timeout policy missing")
need("persistentCacheHit" in raw and "workerWaitMs" in raw, "RAW preview evidence telemetry missing")
need("EstimateMsgp" not in read("src/auto_optimize.cpp"), "zombie EstimateMsgp returned")

# Product 2-4
need("wheelBehavior" in settings and "WM_MOUSEHWHEEL" in main and "normalWheelRemainder_" in main, "wheel/HWHEEL policy missing")
need("allowAutomaticHdr360" not in main and "Normal browsing is always flat 2D" in main, "HDR/PIC default-2D policy missing")
need("CopyOriginalFileToClipboard" in clipboard and "CF_HDROP" in clipboard, "original-file clipboard semantics missing")

# Product 5-8 / Architecture
need(
    "AUTO_OPT_PROFILE" in main and
    "stage=interactive-compose" in main and
    "mode=async-dispatch" in main and
    "renderMs=" in main and
    "presentMs=" in main and
    "status=" in main and
    "degraded=" in main and
    "stage=restore-ready" in main and
    "restoreMs=" in main and
    "readyMs=" in main and
    "artifactEligible=" in main,
    "Auto Optimize ownership profiling missing",
)
need("Local\\\\QiewerThumbnailPreviewHostSlots.v1" in thumb and "JOB_OBJECT_LIMIT_PROCESS_MEMORY" in thumb, "Explorer helper admission/memory boundary missing")
need("CleanupAgedThumbnailTempFiles" in thumb and "queueWaitMs" in thumb, "thumbnail TEMP cleanup/measurement missing")
need("ServiceResourceBudgetObservation" in main_effective and "RequestSoftReclaim" in main_effective, "ResourceBudget runtime observation/reclaim missing")

# Product 9-14
need("Windows.Media.Ocr" in ocr and "OcrEngine" in ocr and "ocrEngine" in settings, "Windows local OCR backend missing")
need("ToggleGifPlayback" in main and "StepGifFrame" in main and "ExportCurrentAnimationFrame" in main, "animated playback controls missing")
need("compareCurtainActive_" in main and "DrawCompareCurtainView" in main and "垂直幕帘" in main, "Compare Curtain presentation missing")
need("PdfTextMatchRect" in pdf and "DrawPdfSearchHighlights" in pdf and "CurrentSearchMatch" in pdf, "PDF search geometry/highlight missing")
need("gesturePanActive_" in main and "WM_GESTURE" in main and "OverscrollState" in main and "ComputeUnlockedPanBounds" in main, "touch/overscroll authority reuse missing")

# Product 15 / Maintenance 2-3
need("DXGI_FORMAT_R16G16B16A16_FLOAT" in preview and "DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709" in preview and "advancedColorOutput_" in preview, "Advanced Color scRGB output path missing")
need('src/viewer_app_clipboard.inc' in cmake and '#include "viewer_app_clipboard.inc"' in main, "clipboard physical split missing")
need("QiewerTestReachabilityAudit" in cmake and (ROOT / "tools/audit_test_reachability.py").is_file(), "test reachability authority missing")

print("Qiewer R3 all-batches source contract: PASS")
