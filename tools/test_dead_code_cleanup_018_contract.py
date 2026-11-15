#!/usr/bin/env python3
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
SETTINGS_H = (ROOT / "src/settings.h").read_text(encoding="utf-8")
SETTINGS_PERSIST = (ROOT / "src/settings_persistence.cpp").read_text(encoding="utf-8")
SAVE_H = (ROOT / "src/save_policy.h").read_text(encoding="utf-8")
SAVE_CPP = (ROOT / "src/save_policy.cpp").read_text(encoding="utf-8")

failures = []
def require(ok, message):
    if not ok:
        failures.append(message)

retired_main = (
    "autoOptimizeEnabled_", "autoOptimizeBaseDirty_", "autoOptimizeInputImage_",
    "autoOptimizeSource_", "autoOptimizeFull_", "autoOptimizeLuminanceFull_",
    "autoOptimizeColorFull_", "autoOptimizeComposite_", "autoOptimizeBitmap_",
    "autoOptimizePlan_", "autoOptimizeStrength_", "autoOptimizeLuminanceStrength_",
    "autoOptimizeColorStrength_", "strengthPopupVisible_", "strengthSliderHovered_",
    "strengthSliderDragging_", "optimizeStrengthDragActive_", "autoOptimizeCompositePending_",
    "lastAutoOptimizeDragPreviewTick_", "autoOptimizeDragBaseIdentity_",
    "autoOptimizeDragSource_", "autoOptimizeDragLuminance_", "autoOptimizeDragColor_",
    "holdOriginalView_", "kButtonOptimizeStrengthToggle", "strengthToggleButton_",
    "StrengthPopupRect", "StrengthTrackRect", "StrengthThumbX", "StrengthSliderHitIndex",
    "SetStrengthPopupVisible", "DrawStrengthPopupBackground", "BeginStrengthSliderDrag",
    "UpdateStrengthSliderDrag", "EndStrengthSliderDrag", "HandleStrengthSliderWheel",
    "ResetStrengthSliderFromPoint", "BeginHoldOriginalPreview", "RefreshAutoOptimizeComposite",
    "ClearAutoOptimizeDragPreview", "EnsureAutoOptimizeDragPreview",
    "RefreshAutoOptimizeDragPreview", "SetAutoOptimizeStrengthValue",
    "CommitAutoOptimizePreviewForEdit", "RefreshAutoOptimizeBitmap",
    "flipToggleAutoOptimizeEnabled_", "flipToggleMasterStrength_",
    "flipToggleLuminanceStrength_", "flipToggleColorStrength_",
    "invertToggleAutoOptimizeEnabled_", "invertToggleMasterStrength_",
    "invertToggleLuminanceStrength_", "invertToggleColorStrength_",
    "invertToggleImageMatchesSource_",
    "snapshot.autoOptimizeEnabled", "snapshot.autoOptimizeSource", "snapshot.autoOptimizeFull",
    "snapshot.autoOptimizeLuminanceFull", "snapshot.autoOptimizeColorFull",
)
for token in retired_main:
    require(token not in MAIN, f"retired normal-browser Auto Optimize symbol remains: {token}")

for token in ("autoOptimizeStrength", "autoOptimizeLuminanceStrength", "autoOptimizeColorStrength"):
    require(token not in SETTINGS_H, f"retired AppSettings field remains: {token}")
for key in ("AutoOptimizeStrength", "AutoOptimizeLuminanceStrength", "AutoOptimizeColorStrength"):
    require(key not in SETTINGS_PERSIST, f"retired settings persistence key remains: {key}")

require("constexpr UINT kButtonAutoOptimize = 1014;" in MAIN,
        "live Auto Optimize toolbar command disappeared")
require("case kButtonAutoOptimize:" in MAIN and
        "if (notification == BN_CLICKED) EnterEditWorkspace();" in MAIN,
        "Auto Optimize toolbar command no longer enters EditWorkspace")
require("QuickAutoOptimize" not in MAIN and "SelectEditTool(fasticc::EditTool::AutoOptimize)" in MAIN,
        "retired Quick-O mode remains or editor Auto Optimize tool disappeared")
require("bool EnsureEditorAutoOptimizePlan()" in MAIN and
        "autoState.intent = fasticc::AutoOptimizeIntent{true, 0.80f, 1.0f, 1.0f};" in MAIN,
        "current EditWorkspace Auto Optimize plan/defaults are missing")
for token in ("editorAutoStrengthButton_", "editorAutoLuminanceButton_", "editorAutoColorButton_"):
    require(token in MAIN, f"current EditWorkspace Auto Optimize control missing: {token}")

require("rowPlacements" in MAIN and "centeredLeft" in MAIN and
        "optimizeStrengthGap" not in MAIN,
        "normal toolbar still depends on retired-slot geometry")
require("place(strengthToggleButton_" not in MAIN,
        "retired strength HWND is still laid out")

require("std::uint64_t fullResolutionViewInteractionRevision_ = 0u;" in MAIN,
        "post-017 Local full-resolution interaction revision fix was lost")
require("snapshot.interactionRevision = fullResolutionViewInteractionRevision_;" in MAIN and
        "++fullResolutionViewInteractionRevision_;" in MAIN,
        "full-resolution interaction revision field is no longer live")

require("bool CanUseLosslessSourceTransform(bool imageMatchesSource);" in SAVE_H,
        "save policy did not collapse to the live source-identity input")
require("bool CanUseLosslessSourceTransform(bool imageMatchesSource)" in SAVE_CPP and
        "return imageMatchesSource;" in SAVE_CPP,
        "save policy still carries retired Auto Optimize state")
require("autoOptimizeEnabled" not in SAVE_CPP + SAVE_H and "autoOptimizeStrength" not in SAVE_CPP + SAVE_H,
        "save policy still names retired legacy Auto Optimize parameters")
rotate = MAIN.split("void RotateCurrent(bool clockwise)", 1)[-1].split("void FlipCurrent(", 1)[0]
save_render = MAIN.split("bool SaveRenderedRecipeResult(", 1)[-1].split("void HandleRecipeSaveReady(", 1)[0]
require(all(symbol not in MAIN for symbol in (
    "ToolbarRotationAutoSaveState", "toolbarRotationAutoSave_",
    "BeginToolbarRotationAutoSave(", "ToolbarRotationAutoSaveDisplayedSourceMatches(",
    "ToolbarRotationAutoSaveResultMatches(", "DeferToolbarRotationNavigation(",
    "RotateCurrentJpegLosslessly(")),
    "retired toolbar rotation direct-disk and deferred navigation state must be absent")
require("EnsureQuickRasterEditSession()" in rotate and
        "crop.RotateQuarterTurn(clockwise);" in rotate and
        "editWorkspaceRuntime_.Session().Checkpoint(" in rotate and
        "fasticc::CanUseLosslessSourceTransform(currentImageMatchesSource_)" not in rotate and
        "RotateCurrentJpegLosslessly(" not in rotate and
        "PureJpegLosslessQuarterTurnsForSave(result)" in save_render and
        "TryStageAndCommitLosslessJpegRotation(" in save_render,
        "browse rotation must use Quick Session and defer any lossless source transform to save worker")

TOOLTIP_H = (ROOT / "src/tooltip_catalog.h").read_text(encoding="utf-8")
TOOLTIP_CPP = (ROOT / "src/tooltip_catalog.cpp").read_text(encoding="utf-8")
require("TooltipId::AutoOptimize" in TOOLTIP_CPP, "live Auto Optimize entry tooltip disappeared")
for retired_tip in ("OptimizeMaster", "OptimizeLuminance", "OptimizeColor"):
    require(retired_tip not in TOOLTIP_H + TOOLTIP_CPP,
            f"retired normal-browser Auto Optimize tooltip remains: {retired_tip}")

if failures:
    print("DEAD CODE CLEANUP 018 CONTRACT FAILED")
    for failure in failures:
        print("-", failure)
    sys.exit(1)
print("DEAD CODE CLEANUP 018 CONTRACT PASS")
