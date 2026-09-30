from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8", errors="replace")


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
require("place(controls[i].first, ox, optionY, widths[i], buttonSize);", "editor crop full-height edit geometry")
require("place(cropPixelWidthEdit_, x, rowY, widths[wi], buttonSize);", "crop workspace width full-height geometry")
require("place(cropPixelHeightEdit_, x, rowY, widths[wi], buttonSize);", "crop workspace height full-height geometry")

# 013-05: direct-C is one-shot. Confirm saves/exits when changed, exits directly
# when unchanged; Cancel exits immediately without converting ordinary Edit-Crop
# into a one-shot flow.
require("const bool quickCrop = quickEditAction_ == QuickEditAction::Crop;", "quick crop mode capture")
require("if (!editWorkspaceRuntime_.Session().HasUnsavedChanges())", "unchanged quick-crop direct exit")
require("QueueQuickEditSaveAndExit(QuickEditAction::Crop);", "changed quick-crop save and exit")
require("if (quickCrop) BeginEditWorkspaceExitAnimation();", "quick-crop cancel exit")

# 013-06: O preselects Auto Optimize before the first layout and presents the whole
# editor hierarchy before synchronous analysis. This prevents a rail-only frame.
require("const bool quickAutoOptimizeEntry = quickEditAction_ == QuickEditAction::AutoOptimize;", "quick O entry gate")
enter_start = MAIN.index("    bool EnterEditWorkspace()")
enter_end = MAIN.index("    void HandleEditWorkspacePrepareTerminal", enter_start)
ENTER = MAIN[enter_start:enter_end]

def require_enter_order(first: str, second: str, label: str) -> None:
    a = ENTER.find(first)
    b = ENTER.find(second)
    if a < 0 or b < 0 or a >= b:
        raise AssertionError(f"bad EnterEditWorkspace order for {label}: {first!r} -> {second!r}")

require_enter_order(
    "editActiveTool_ = fasticc::EditTool::AutoOptimize;",
    "LayoutToolbarButtons();",
    "Auto Optimize selected before first editor layout",
)
require("RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN", "coherent first-frame redraw")
require_enter_order(
    "RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN",
    "if (!EnsureEditorAutoOptimizePlan())",
    "complete editor frame before Auto Optimize analysis",
)

print("PASS: Human Revision 013 contract")
