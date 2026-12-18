from pathlib import Path

from viewer_app_source import read_viewer_app_main_body


ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)


def need(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


need("SetToolbarAutoHideStateImmediate(startToolbarHidden, false);\n        toolbarHoldHiddenAfterContentTypeChange_ = startToolbarHidden;" in MAIN,
     "startup does not pre-hide the toolbar")
need("toolbarHoldHiddenAfterContentTypeChange_ = true;" in MAIN,
     "startup toolbar can reveal before pointer intent")
need("const float revealWidth = baseWidth * 1.10f;" in MAIN and
     "ToolbarStationaryHoldZoneContainsPoint" in MAIN,
     "toolbar 110-percent stationary hold zone is missing")

need("DrawNormalThumbnailBrowserTransitionOverlay" in MAIN and
     "BeginNormalThumbnailBrowserTransition(true)" in MAIN and
     "BeginNormalThumbnailBrowserTransition(false)" in MAIN,
     "normal thumbnail browser reversible transition is incomplete")
need("normalThumbnailBrowserState_.hoverItem" in MAIN and
     "UpdateNormalThumbnailBrowserHover" in MAIN and
     "if (hovered)" in MAIN,
     "normal thumbnail hover feedback is missing")
close_finalizer = MAIN.split("bool FinalizeNormalThumbnailBrowserCloseIfReady(bool invalidate = true) {", 1)[1].split(
    "void BeginNormalThumbnailBrowserTransition(bool closing) {", 1)[0]
need("UpdateToolbarState();\n        if (invalidate) InvalidateImageViewport();" in close_finalizer,
     "thumbnail close can leave native edit controls disabled on the ticker path")
close_owner = MAIN.split("void CloseThumbnailInputOwner() {", 1)[1].split(
    "bool HandleThumbnailSearchEscape() {", 1)[0]
need("ToggleViewportThumbnailBrowserAtCursor(false, true)" in close_owner and
     "ThumbnailEscapeComparePane()" in close_owner and "CloseCompareThumbnailBrowser(pane)" in close_owner and
     "for (" not in close_owner,
     "Escape must close only the current Normal/Compare thumbnail input owner")
thumbnail_key = MAIN.split("bool HandleThumbnailKey(WPARAM key) {", 1)[1].split(
    "void ClearThumbnailSearchQuery() {", 1)[0]
need("key == VK_ESCAPE" in thumbnail_key and "HandleThumbnailSearchEscape()" in thumbnail_key,
     "wall Escape must use the shared search-state route before closing")

need("ConfirmManualOriginalReplacement" not in MAIN,
     "manual Original replacement confirmation still exists")
need("BuildTrackedComparisonSourcesForReplacementOriginal(source.path)" in MAIN and
     "BuildTrackedComparisonSourcesForReplacementOriginal(*nextBase)" in MAIN and
     "PlanCompareFollowerPaths(replacementPath, current, canFollow" in MAIN and
     "ReplaceInFlightFamilyFollower(role, source)" in MAIN,
     "matching comparison roles are not synchronized after Original replacement")

need("if (CurrentFileUsesStandaloneViewer()) return;" in MAIN,
     "standalone PDF/model view still permits sequential navigation")
need("BrowseContentKindForPath(files_[targetIndex]) == BrowseContentKind::Image2D" in MAIN,
     "image navigation does not skip model files")
need("OpenNormalThumbnailBrowserItem" in MAIN and "NavigateThumbnailBrowserToFolder" in MAIN,
     "thumbnail browser must retain live item-open and folder-navigation authority")

print("PASS: startup toolbar, thumbnail transition, compare sync, and model isolation contract")
