from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8", errors="replace")
RAW = (ROOT / "src" / "raw_worker.cpp").read_text(encoding="utf-8", errors="replace")
AUTO = (ROOT / "src" / "auto_optimize.cpp").read_text(encoding="utf-8", errors="replace")
PSD = (ROOT / "external" / "PsdQuickEdit" / "src" / "psd_quick_edit_window.cpp").read_text(encoding="utf-8", errors="replace")
ASSET = (ROOT / "external" / "QiewerAdvancedPreview" / "preview" / "src" / "asset_loaders.cpp").read_text(encoding="utf-8", errors="replace")
RENDERER = (ROOT / "external" / "QiewerAdvancedPreview" / "preview" / "src" / "preview_renderer.cpp").read_text(encoding="utf-8", errors="replace")
CHROME = (ROOT / "src" / "viewer_app_chrome.inc").read_text(encoding="utf-8", errors="replace")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


main_retired = (
    "ConfirmLargeCropScalePrompt", "StartCropDiscardVisualAnimation",
    "ToggleThumbnailSortDirection", "NavigateToFromThumbnail",
    "ConfirmEditorTransientAction", "kToolbarTextHorizontalPadding",
    "kFastBrowseHoldThresholdMs", "kPdfPageStatus", "kMessagePdfOcrProgress",
    "kDefaultSequenceFps", "kStartupCompareMaximumItems",
    "normalThumbnailSearchInputActive_", "advancedPreviewHdrAutoPending_",
    "redactBrushCursorInsideImage_", "kHighDetailFeedbackTimerId",
    "kUltraLargeFitDemoteTimerId", "HighDetailButtonState",
    "highDetailPromoteInFlight_", "DrawHighDetailPromoteCapsule",
    "cropDiscardVisualActive_", "cropDiscardBitmap_",
    "kButtonCropScaleUnit", "kButtonCropScaleLabel", "kEditCropScale",
    "cropScaleFactor_", "ReadCropScaleFactor", "kMessageAutoOptimizeReady",
    "AutoOptimizeAsyncResult", "HandleAutoOptimizeReady", "autoOptimizeBusy_",
    "autoOptimizeGeneratingFull_",
)
for token in main_retired:
    require(token not in MAIN, f"retired main route returned: {token}")
require("advancedPreviewHdrAutoPending_" not in CHROME,
        "retired HDR auto-pending compatibility state returned in chrome include")

for text, tokens in (
    (RAW, ("ExtractShellThumbnailToBytes",)),
    (AUTO, ("RgbToYCrCb", "YCrCbToRgb")),
    (PSD, ("NativeCompositedImagePreview", "RasterHasTransparency")),
    (ASSET, ("IsPbrTextureFile",)),
    (RENDERER, ("MipCount",)),
):
    for token in tokens:
        require(token not in text, f"retired leaf helper returned: {token}")

# Accepted post-016 behavior remains the authority after cleanup.
for token in (
    "kTrackedTooltipHoverTimerId = 133",
    "kOperationTooltipHoverTimerId = 134",
    "kTooltipHoverDelayMs = 500",
    "next.scale = 1.0;",
    "EnsureEditorAutoOptimizePlan()",
    "kMessageQueryStartupInitialImage",
    "gpuResourceBudgetOwner_",
):
    require(token in MAIN, f"protected post-016 authority missing: {token}")

print("PASS: dead-code cleanup 017 contract")
