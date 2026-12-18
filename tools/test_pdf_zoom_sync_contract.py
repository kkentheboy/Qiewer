#!/usr/bin/env python3
"""Source contract for PDF zoom/page replacement continuity.

The PDF page renderer is asynchronous.  This contract protects the two pieces
that cannot be proven by a normal unit test: the old texture remains available
until a replacement is ready, and all transform state moves together when the
replacement raster has a different pixel size.
"""

from pathlib import Path

from viewer_app_source import read_viewer_app_main_body


ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
PDF_RUNTIME = (ROOT / "src" / "pdf_session_runtime.h").read_text(encoding="utf-8-sig")


def block(start: str, end: str) -> str:
    begin = MAIN.index(start)
    finish = MAIN.index(end, begin + len(start))
    return MAIN[begin:finish]


DISPLAY = block("void DisplayPdfPageImage(", "std::uint32_t PdfNavigationBasePage()")
REQUEST = block("void RequestPdfPage(", "void EnterPdfDocument(")
PREFETCH = block("void QueuePdfPagePrefetch(", "void QueuePdfNavigationPrefetch(")

# The asynchronous result must be uploaded before the current bitmap is
# released.  This is the PDF equivalent of the normal image upgrade path.
prepare = DISPLAY.index("ID2D1Bitmap* replacementBitmap")
commit = DISPLAY.index("currentImage_ = image")
assert prepare < commit, "PDF replacement texture is not prepared before state mutation"
assert "CreateBitmapForImage(*image, &replacementBitmap)" in DISPLAY

# Presentation ownership is centralized so tiled and single-bitmap state are
# retired together.  Keep both releases in the helper, in reset-then-bitmap
# order, rather than relying on a stale inlined bitmap release at each caller.
PRESENTATION_RELEASE = block(
    "void ReleaseCurrentImagePresentation() noexcept {",
    "void ReleaseComparePanePresentation(",
)
reset_tiled_presentation = PRESENTATION_RELEASE.index("normalTiledPresentation_.Reset();")
release_bitmap = PRESENTATION_RELEASE.index("SafeRelease(bitmap_);")
assert reset_tiled_presentation < release_bitmap, (
    "current image presentation must reset tiled state before releasing bitmap state"
)

# The PDF replacement path must retire the old presentation before committing
# the new bitmap.  Bound this check to the prepared replacement transaction so
# an unrelated helper call cannot satisfy it.
replacement_end = DISPLAY.index("\n        replacementBitmap = nullptr;", prepare)
PDF_REPLACEMENT = DISPLAY[prepare:replacement_end]
release_presentation = PDF_REPLACEMENT.index("ReleaseCurrentImagePresentation();")
commit_replacement = PDF_REPLACEMENT.index("bitmap_ = replacementBitmap;")
assert release_presentation < commit_replacement, (
    "PDF replacement commits a bitmap before releasing the old presentation"
)

# A high-resolution raster swap must preserve the active and pending zoom, the
# optional ease animation, and the image-space anchor in one coordinate change.
for token in (
    "actualZoom_ = scaleRasterRelative(actualZoom_",
    "zoomTarget_ = scaleRasterRelative(zoomTarget_",
    "pdfRuntime_.SetZoom(scaleRasterRelative(pdfRuntime_.Zoom()",
    "zoomAnimStartScale_ = scaleRasterRelative(zoomAnimStartScale_",
    "zoomAnimTargetScale_ = scaleRasterRelative(zoomAnimTargetScale_",
    "zoomAnchorImage_.x /= safeRatio",
    "zoomAnchorImage_.y /= safeRatio",
):
    assert token in DISPLAY, f"PDF zoom replacement state is not synchronized: {token}"

# A page change must not leave the old page's animation ticker running against
# the new raster and stale anchor coordinates.
assert "if (!preserveView && zoomAnimating_)" in DISPLAY
assert "StopSmoothZoomTicker();" in DISPLAY
assert "zoomAnimating_ = false;" in DISPLAY
assert "zoomEaseInOut_ = false;" in DISPLAY

# Non-preserving page navigation still commits a matching target scale and
# clears the previous page's anchor.
assert "actualZoom_ = pdfRuntime_.Zoom(); zoomTarget_ = actualZoom_;" in DISPLAY
assert "zoomAnchorImage_ = D2D1::Point2F();" in DISPLAY
assert "pdfRuntime_.QueuePageRequest(PdfPageRequestState" in REQUEST

# A prefetched neighbor can be smaller than the requested foreground raster.
# It may be used only when it meets the edge demand; if it is used during
# navigation, the raw raster zoom must be converted by the old/new page width.
assert "PdfSessionRuntime::PageImageMeetsPreview(*cached, previewEdge," in REQUEST
assert "DisplayPdfPageImage(cached, preserveView, previewEdge, placement, pageIndex, true);" in REQUEST
assert prepare < DISPLAY.index("pdfRuntime_.CommitCachedPage(*requestedPage)") < commit
assert "pdfRuntime_.ReservePagePrefetch(pageIndex, previewEdge, generation," in PREFETCH
assert "const bool meets=" in PDF_RUNTIME
assert "PageImageMeetsPreview(*cached->second.image,previewEdge,descriptor)" in PDF_RUNTIME
assert "const float pageRasterRatio" in DISPLAY
assert "pdfRuntime_.SetZoom(std::clamp(pdfRuntime_.Zoom() * pageRasterRatio, 0.01f, 64.0f));" in DISPLAY
assert "pdfRuntime_.SetZoom(scaleRasterRelative(pdfRuntime_.Zoom(), 0.01f, 64.0f));" in DISPLAY

print("PASS: PDF zoom/page replacement keeps texture and transform state synchronized")
