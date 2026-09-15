from pathlib import Path
import sys


root = Path(__file__).resolve().parents[1]
main = (root / "src" / "main.cpp").read_text(encoding="utf-8")
thumbnail_provider = (root / "thumbnail" / "QiewerThumbnail.cpp").read_text(encoding="utf-8")
failures = []


def need(condition, message):
    if not condition:
        failures.append(message)


need("constexpr bool kToolbarRotatePersists = true;" in main,
     "toolbar rotation is still gated by the preference")
rotation_start = main.find("void RotateCurrent(bool clockwise)")
rotation_end = main.find("void FlipCurrent(bool horizontal)", rotation_start)
rotation = main[rotation_start:rotation_end]
jpeg_branch_start = rotation.find("HasExtension(original, {L\".jpg\", L\".jpeg\", L\".jpe\", L\".jfif\"})")
jpeg_branch_end = rotation.find("if (!EnsureRecipeSource())", jpeg_branch_start)
jpeg_branch = rotation[jpeg_branch_start:jpeg_branch_end]
need(jpeg_branch_start >= 0 and jpeg_branch_end > jpeg_branch_start and
     "RotateCurrentJpegLosslessly(clockwise, &commitIdentity)" in jpeg_branch,
     "JPEG toolbar rotation lacks the guarded lossless route")
need("SaveImageOverOriginal(*physicalFallback, &commitIdentity)" not in jpeg_branch and
     "physicalFallback" not in jpeg_branch,
     "JPEG toolbar rotation still contains an unapproved lossy physical fallback")
need("ShowToast(L\"旋转未保存\");" in jpeg_branch and
     "RollbackLatestUndoSnapshotIfImage(preEditImage);" in jpeg_branch and
     "return;" in jpeg_branch,
     "JPEG lossless failure does not surface failure and roll back")

need("void ToggleViewportThumbnailBrowserAtCursor(bool useActiveComparePane = false, bool closeOnly = false)" in main and
     "if (closeOnly) return;" in main and
     "ToggleViewportThumbnailBrowserAtCursor(false, true);" in main,
     "Esc close is not idempotent")

need("bool RequiresBlackPreviewBackdrop() const noexcept" in main and
     "advancedPreviewHost_.AdvancedActive() && !advancedPreviewHost_.Browse2DActive()" in main and
     "const bool previewBackdropBlack = RequiresBlackPreviewBackdrop()" in main,
     "ordinary Preview2D is not separated from the black advanced backdrop")

need("bool ShouldUsePreviewCoreThumbnailFallback(" in main and
     "HasExtension(candidate, {L\".hdr\"})" in main and
     "HasExtension(candidate, {L\".exr\", L\".pic\"})" in main and
     "ShouldUsePreviewCoreThumbnailFallback(candidate, maximumEdge)" in main,
     "EXR/HDR/PIC thumbnail admission and fallback lack one shared authority")

thumbnail_start = main.find("ID2D1Bitmap* ThumbnailBitmapForPath(")
thumbnail_end = main.find("std::optional<CompareRole>", thumbnail_start)
thumbnail = main[thumbnail_start:thumbnail_end]
need("return size.width > 0u && size.height > 0u;" in thumbnail and
     "!thumb || thumb->width == 0u || thumb->height == 0u" in thumbnail,
     "zero-sized bitmap can still enter thumbnail presentation")

need("bool BitmapHasNonZeroDimensions(HBITMAP bitmap) noexcept" in thumbnail_provider and
     "const auto acceptThumbnailResult = [&]() noexcept -> HRESULT" in thumbnail_provider and
     "if (!BitmapHasNonZeroDimensions(*bitmap))" in thumbnail_provider and
     "return WINCODEC_ERR_BADIMAGE;" in thumbnail_provider,
     "thumbnail parser/result path lacks durable non-zero bitmap verdict")

if failures:
    print("PRODUCT REPAIR v11.10.5-A CONTRACT FAILED")
    for failure in failures:
        print("-", failure)
    sys.exit(1)
print("PRODUCT REPAIR v11.10.5-A CONTRACT PASS")
