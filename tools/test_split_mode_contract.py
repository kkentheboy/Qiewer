from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
main = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
ui = (ROOT / "src/split_ui.inc").read_text(encoding="utf-8")
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
browse = (ROOT / "src/browse_runtime.cpp").read_text(encoding="utf-8")
tests = (ROOT / "tools/tests/test_core.cpp").read_text(encoding="utf-8")

errors = []
def need(ok, message):
    if not ok:
        errors.append(message)

need("WrapBrowseIndex(target, files_.size(), direction)" in main,
     "normal navigation does not use circular WrapBrowseIndex")
need("currentIndex_ == 0u ? L\"上一张图片（回到最后一张）\"" in main,
     "first-image previous tooltip does not advertise wrap-to-last")
need("currentIndex_ > 0" not in main[main.find("void UpdateToolbarState()"):main.find("void UpdateToolbarState()") + 9000],
     "previous browse button is still disabled at index 0")
need("itemCount - 1u" in browse and ": 0u;" in browse,
     "browse wrap helper is incomplete")

first_group = '''        add(kOperationCompare, L"对比");
        add(kOperationSplit, L"切割拼图");
        items.push_back(ContextPopupItem{0u, L"", false, true});'''
need(first_group in main, "切割拼图 is not in the approved 工具 workflow group")
need('editorToolCropButton_ = CreateOwnerButton(L"裁剪缩放"' in main,
     "裁剪缩放 is missing from the independent 编辑 workspace")
need("WorkspaceMode::Split" in main and '#include "split_ui.inc"' in main,
     "Split workspace/UI integration is missing")
for source in ("src/split_detector.cpp", "src/split_session.cpp", "src/split_ui.inc"):
    need(source in cmake, f"CMake target missing {source}")

need("DetectSplitLayout(view)" in ui, "automatic split detector is not wired")
need("DetectForcedGridSplit(view, forcedRows, forcedCols)" in ui,
     "forced Rows x Cols re-detection is not wired")
need("DetectLongImageSplit(view)" in ui, "long-image re-detection is not wired")
need("DetectWideImageSplit(view)" in ui, "wide-image re-detection is not wired")
need("BuildSplitRects(" in ui and "exportBoundaries, 1" in ui,
     "final output does not apply the single 1px safety inset")
need("ResolveLongExportBoundaries(" in ui,
     "export-time local boundary refinement is not wired")
need("const float hit = UiF(20.0f);" in ui,
     "manual-boundary wide hit target regressed")
need("CommitDraggedBoundary(\n                *splitDragBoundaryIndex_, splitDragBefore_, splitDragPreview_)" in ui,
     "manual guide dragging still snaps away from the pointer")
need('CreateOwnerButton(L"长图"' in ui and 'CreateOwnerButton(L"横图"' in ui and
     'CreateOwnerButton(L"宫格"' in ui and
     ui.find('CreateOwnerButton(L"长图"') < ui.find('CreateOwnerButton(L"横图"') < ui.find('CreateOwnerButton(L"宫格"'),
     "split mode button order is not 长图-横图-宫格")
need("splitSession_.Undo()" in ui, "split undo is not wired")
need("DraggingBoundary" in ui and "PendingClick" in ui and "Panning" in ui,
     "split interaction state machine is incomplete")
need("D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR" in ui,
     "source-pixel cut lens is not nearest-neighbor")
need("SeparatorBand" in ui and "FillRectangle" in ui,
     "separator bands are not visualized")
need("manualEdited" in (ROOT / "src/split_session.cpp").read_text(encoding="utf-8"),
     "manual-edit state is missing")
need("DetectSplitLayout(framedView)" in tests and "DetectSplitLayout(longView)" in tests,
     "auto grid/long split core regression tests are missing")
need("manualAnchor" in tests and "anchoredExport" in tests and "anchoredRects" in tests,
     "manual-anchor export refinement and 1px inset regression coverage is missing")

# Split UI terminology must not expose model/AI/algorithm implementation names.
for forbidden in ("智能切图", "AI切图", "模型切图", "灰度切图"):
    need(forbidden not in ui, f"forbidden split UI term remains: {forbidden}")

if errors:
    print("SPLIT MODE CONTRACT FAILED")
    for e in errors:
        print(f"- {e}")
    sys.exit(1)
print("SPLIT MODE CONTRACT PASS")
