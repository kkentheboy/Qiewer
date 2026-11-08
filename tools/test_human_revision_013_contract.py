from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8", errors="replace")
EDIT = (ROOT / "src" / "viewer_app_edit.inc").read_text(encoding="utf-8")


def require(token: str, label: str) -> None:
    if token not in MAIN:
        raise AssertionError(f"missing {label}: {token}")


def require_order(first: str, second: str, label: str) -> None:
    a = MAIN.find(first)
    b = MAIN.find(second)
    if a < 0 or b < 0 or a >= b:
        raise AssertionError(f"bad order for {label}: {first!r} -> {second!r}")


# 013-01: width-driven cards may expose the next partially visible row instead of
# truncating drawing capacity to fully visible rows and leaving usable viewport blank.
require("hasVisiblePartialRow", "partial-row viewport fill authority")
require("const int drawRows = layout.visibleRows + (hasVisiblePartialRow ? 1 : 0);", "partial-row draw capacity")

# 013-02/03: explicit-search semantics stay non-live, while the edit control gains
# vertical centering, an explicit clear affordance, applied-search tint, and a true
# empty result state.
require("fasticc::MakeEditControlVerticallyCentered(thumbnailSearchEdit_);", "search text vertical centering")
require("D2D1_RECT_F searchClearButton{};", "search clear hit target")
require("void ClearThumbnailSearchQuery()", "search clear command")
require("DrawThumbnailSearchClearIcon", "search clear icon")
require("ThumbnailSearchApplied()", "applied-search visual state")
require("D2D1::ColorF(1.0f,0.91f,0.80f", "light orange applied-search background")
require("RGB(255, 232, 204)", "native search edit applied-search background")
require('L"当前搜索条件无匹配结果"', "zero-result message")
require("normalThumbnailRecursiveSearchPending_", "recursive no-result readiness guard")

# 013-04: crop width/height edits use the same full option-row height and a real
# opaque white edit-control background rather than a short hollow-looking band.
require("if (control == cropPixelWidthEdit_ || control == cropPixelHeightEdit_)", "crop edit color routing")
require("SetBkColor(dc, RGB(255, 255, 255));", "crop edit white background")
require("place(control, left, top, right - left, bottom - top);", "editor native slots retain full layout height")
require("placeInspectorControl(EditorControlForInspectorAction(action.id), action.bounds, action.visible)",
        "editor crop edit slots are projected to native controls")
assert "EditorInspectorActionId::CropWidth: return cropPixelWidthEdit_" in EDIT
assert "EditorInspectorActionId::CropHeight: return cropPixelHeightEdit_" in EDIT
require("place(cropPixelWidthEdit_, x, rowY, widths[wi], buttonSize);", "crop workspace width full-height geometry")
require("place(cropPixelHeightEdit_, x, rowY, widths[wi], buttonSize);", "crop workspace height full-height geometry")

# 013-05: direct-C is one-shot. Confirm saves/exits when changed, exits directly
# when unchanged; Cancel exits immediately without converting ordinary Edit-Crop
# into a one-shot flow.
require("const bool quickCrop = quickEditAction_ == QuickEditAction::Crop;", "quick crop mode capture")
require("if (!editWorkspaceRuntime_.Session().HasUnsavedChanges())", "unchanged quick-crop direct exit")
require("QueueQuickEditSaveAndExit(QuickEditAction::Crop);", "changed quick-crop save and exit")
require("if (quickCrop && requestExit) RequestExitEditWorkspace();", "Quick crop cancel follows unsaved-session exit confirmation")

# Quick-O was retired; full editor entry still presents controls atomically.
assert "QuickAutoOptimize" not in MAIN, "retired Quick-O mode must be absent"
require("CommitEditWorkspacePresentationBarrier();", "coherent editor presentation")
print("PASS: Human Revision 013 contract")
