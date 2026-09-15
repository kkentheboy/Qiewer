#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
read = lambda rel: (ROOT / rel).read_text(encoding="utf-8-sig")
main = read("src/main.cpp")
raw = read("src/raw_worker.cpp")
jpeg = read("src/jpeg_fast_decoder.cpp")
version = read("version.iss")


def body(source: str, signature: str, next_signature: str | None = None) -> str:
    start = source.index(signature)
    if next_signature:
        return source[start:source.index(next_signature, start + len(signature))]
    brace = source.index("{", start)
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[start:i + 1]
    raise AssertionError(signature)

assert '#define QiewerVersion "4.5.184"' in version

# RAW display-preview parsing: sensor JPEG is not a display candidate; nested
# EXIF JPEGs cannot truncate the outer RAF preview; v8 invalidates old bad pixels.
for token in (
    "sofMarker", "precision", "components", "IsLosslessJpegSof",
    "PreviewDisplayRank", "candidate.lossless || candidate.precision > 8u",
    "candidate.components >= 3u && candidate.components <= 4u",
    "ParseJpegCandidate", "pendingMarker", "kCacheVersion = 8",
):
    assert token in raw, token
assert "ExtractShellThumbnailToFile(source, output" not in body(raw, "int RunRawWorkerInvocation(")
worker = body(raw, "int RunRawWorkerInvocation(")
assert "DecodeLibRawFullToFile(source, output)" in worker
assert "DecodeWicRawFullToFile(source, output)" in worker
assert "(void)allowShell;" in worker

# Main canvas RAW explicitly disables Shell fallback; explorer badges therefore
# cannot be persisted as image pixels.
raw_decode = body(main, "HRESULT DecodePath(", "bool EnsureFolderScanWorkerStarted()")
assert re.search(r"DecodeRawPreviewIsolated\(\s*path,\s*timeout,\s*false,", raw_decode, re.S)

# Explorer thumbnails are cache-only and badge-sensitive. A miss must fall back
# to Qiewer's own decoder rather than asking Shell to extract again.
explorer = body(main, "HRESULT DecodeExplorerCachedThumbnail(", "HRESULT DecodeShellThumbnail(")
assert "CLSID_LocalThumbnailCache" in explorer
assert "WTS_INCACHEONLY" in explorer
assert "WTS_SCALETOREQUESTEDSIZE" in explorer
assert "ExplorerCachedThumbnailMayAlreadyContainBadge" in main
assert "alreadyBadged" in main
prefetch = body(main, "void StartPrefetchWorker() {", "void RequestPrefetchWorkersStop() {")
assert "CanReuseExplorerThumbnailCachePixels(request.path)" in prefetch
assert "explorerCachePixels = decoded;" in prefetch
assert "DecodeExplorerCachedThumbnail(" in prefetch
assert "DecodePath(" in prefetch

# PSD normal browsing must not silently launch a full document decode.
ready = body(main, "void HandleAsyncImageReady(", "bool SignalUiTerminalMessage(")
assert "merely landing on a PSD must never launch a hidden heavyweight job" in ready
assert "ArmCurrentFullUpgrade(250u, 0u);" not in ready

# GIF target policy outranks remembered zoom mode, including cache-hit navigation.
reset = body(main, "void ResetViewForNewImage(bool forceFastBrowseFit = false)")
assert "!CurrentSourceIsGif()" in reset

# Large raster pipeline: no manual gate, settled >50 MP proxy goes straight to
# native pixels, zoom requests only native, and Fit never re-demotes native raster.
auto = body(main, "bool CurrentProxyNeedsAutomaticNativeUpgrade() const")
assert "kUltraLargeImagePixelsThreshold" in auto
assert "IsRawExtension(path)" in auto and "IsPsdExtension(path)" in auto
settled = body(main, "void PromoteSettledBrowsePreviewIfNeeded()")
assert "ArmCurrentFullUpgrade(250u, 0u);" in settled
zoom = body(main, "void RequestZoomDetailForTarget(float targetZoom)")
assert "QueueFullUpgrade(zoomDetailUpgradePath_, zoomDetailUpgradeGeneration_, 0u);" in zoom
assert "requestFull ? 0u : requestedEdge" not in zoom
high = body(main, "void UpdateHighDetailButtonState()")
assert "HighDetailButtonState::Visible" not in high
hit = body(main, "bool HitTestHighDetailButton(")
assert "return false;" in hit
assert "SetTimer(hwnd_, kUltraLargeFitDemoteTimerId, 3000u, nullptr);" not in main

# Foreground >50 MP JPEG first paint is capped; terminal decode stays on a below-
# normal dedicated worker and blocks speculative neighbours only while CPU decode runs.
for token in ("kUltraLargeForegroundPixels", "kUltraLargeFirstPaintEdge", "effectiveMaximumEdge"):
    assert token in jpeg, token
upgrade_worker = body(main, "void StartUpgradeWorker()")
assert "THREAD_PRIORITY_BELOW_NORMAL" in upgrade_worker
block = body(main, "void BlockSpeculativePrefetchForDetailUpgrade()")
assert "CancelSpeculativePrefetch();" in block
assert "detailUpgradeBlocksPrefetch_.load(std::memory_order_acquire)" in prefetch
assert "ReleaseSpeculativePrefetchAfterDetailUpgrade();" in ready

print("PASS: Qiewer 4.5.177 browse/decode pipeline contract retained in 4.5.184")
