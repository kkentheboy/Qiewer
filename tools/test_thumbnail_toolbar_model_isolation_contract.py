from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")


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
need("key == VK_ESCAPE && workspaceMode_ == WorkspaceMode::Normal" in MAIN and
     "closedThumbnailBrowser" in MAIN,
     "Escape does not close normal and compare thumbnail browsers")

need("ConfirmManualOriginalReplacement" not in MAIN,
     "manual Original replacement confirmation still exists")
need("SyncComparisonRolesForReplacementOriginal" in MAIN and
     "FindPrefixCompareCandidateForPath(\n                replacementPath, currentDescriptor, true)" in MAIN,
     "matching comparison roles are not synchronized after Original replacement")

need("if (CurrentFileUsesStandaloneViewer()) return;" in MAIN,
     "standalone PDF/model view still permits sequential navigation")
need("BrowseContentKindForPath(files_[targetIndex]) == BrowseContentKind::Image2D" in MAIN,
     "image navigation does not skip model files")
need("OpenNormalThumbnailBrowserItem" in MAIN and "NavigateThumbnailBrowserToFolder" in MAIN,
     "thumbnail browser must retain live item-open and folder-navigation authority")

print("PASS: startup toolbar, thumbnail transition, compare sync, and model isolation contract")
