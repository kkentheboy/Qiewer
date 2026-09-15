from pathlib import Path


root = Path(__file__).resolve().parents[1]
main = (root / "src" / "main.cpp").read_text(encoding="utf-8")

required = [
    "DecodePreviewCoreHdrThumbnail",
    "qiewer::preview::LoadHdrImage",
    "route == qiewer::integration::BrowseRoute::DeferredPreview2D",
    "HasExtension(candidate, {L\".hdr\"})",
    "maximumEdge > 0u && maximumEdge <= kThumbnailPreviewEdge",
]
missing = [token for token in required if token not in main]
if missing:
    raise SystemExit("missing HDR thumbnail one-shot contract: " + ", ".join(missing))

forbidden = [
    "TraceOneShotNavigationOrder",
    "TraceOneShotResourceSnapshot",
    "TraceNormalThumbnail",
    "TraceThumbnailResource",
    "TracePsdTiming",
    "HdrSubstageTelemetry",
    "QIEWER_DIAG_HDR_CACHE_BYPASS",
]
present = [token for token in forbidden if token in main]
if present:
    raise SystemExit("diagnostic-only HDR/thumbnail residue: " + ", ".join(present))

if "(thumbnailRequest && ShouldUsePreviewCoreThumbnailFallback(candidate, maximumEdge))" not in main:
    raise SystemExit("DeferredPreview2D thumbnail admission does not use the shared capability")
if "HasExtension(candidate, {L\".hdr\"})" not in main or "HasExtension(candidate, {L\".exr\", L\".pic\"})" not in main:
    raise SystemExit("shared thumbnail capability does not cover EXR/HDR/PIC")
if "maximumEdge > 0u && maximumEdge <= kThumbnailPreviewEdge" not in main:
    raise SystemExit("zero-edge DecodePath is still admitted to the PreviewCore thumbnail fallback")
if "foreground-worker-" in main or "prefetch-worker-" in main:
    raise SystemExit("dead diagnostic resourceId lineage remains in worker setup")
if "Temporary F-thumbnail diagnostic correlation" in main:
    raise SystemExit("false diagnostic-correlation comment remains on production GPU state")
if "Per-paint GPU-upload throttling keeps thumbnail presentation responsive" not in main:
    raise SystemExit("GPU thumbnail promotion state lacks an accurate production comment")

print("PASS: HDR F-thumbnail preserves DeferredPreview2D routing and PreviewCore decode")
