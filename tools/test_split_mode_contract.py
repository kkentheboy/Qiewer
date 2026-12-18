from pathlib import Path
import re
import sys

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
main = read_viewer_app_main_body(ROOT)
ui = (ROOT / "src/split_ui.inc").read_text(encoding="utf-8")
operation_gate = (ROOT / "src/operation_gate.h").read_text(encoding="utf-8")
split_session = (ROOT / "src/split_session.cpp").read_text(encoding="utf-8")
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
browse = (ROOT / "src/browse_runtime.cpp").read_text(encoding="utf-8")
tests = (ROOT / "tools/tests/test_core.cpp").read_text(encoding="utf-8")

errors = []
def need(ok, message):
    if not ok:
        errors.append(message)

def section(text, begin, end):
    start = text.index(begin)
    finish = text.index(end, start)
    return text[start:finish]

need("WrapBrowseIndex(target, files_.size(), direction)" in main,
     "normal navigation does not use circular WrapBrowseIndex")
need("currentIndex_ == 0u ? L\"上一张图片（回到最后一张）\"" in main,
     "first-image previous tooltip does not advertise wrap-to-last")
need("currentIndex_ > 0" not in main[main.find("void UpdateToolbarState()"):main.find("void UpdateToolbarState()") + 9000],
     "previous browse button is still disabled at index 0")
need("itemCount - 1u" in browse and ": 0u;" in browse,
     "browse wrap helper is incomplete")

first_group = '''        add(kOperationCompare, L"对比");
        add(kOperationSplit, L"切割图片");
        add(kOperationCollage, L"拼合图片");
        items.push_back(ContextPopupItem{0u, L"", false, true});'''
need(first_group in main, "切割图片 is not in the approved 工具 workflow group")
need('editorToolCropButton_ = CreateOwnerButton(L"裁剪"' in main,
     "裁剪 is missing from the independent 编辑 workspace")
need("WorkspaceMode::Split" in main and '#include "split_ui.inc"' in main,
     "Split workspace/UI integration is missing")
enter_split = section(ui, "void EnterSplitMode()", "void HandleSplitReady(")
split_source_admission = section(ui, "bool SplitSourceHasVerifiablePixelDimensions(", "void EnterSplitMode()")
need('HasExtension(CurrentSourcePath(), {L".svg"})' in split_source_admission and
     "Windows Shell 栅格预览" in split_source_admission and
     "无法核实原矢量的像素尺寸" in split_source_admission and
     "SplitSourceHasVerifiablePixelDimensions(&sourceReason)" in enter_split and
     enter_split.index("SplitSourceHasVerifiablePixelDimensions(&sourceReason)") < enter_split.index("SetWorkspaceMode(WorkspaceMode::Split)"),
     "SVG Split admission must refuse Shell raster pixels whose vector source dimensions are unverified")
operation_available = section(main, "bool OperationAvailable(UINT id", "const wchar_t* OperationHelpText(")
split_admission_case = section(operation_available, "case kOperationSplit:", "case kOperationCompress:")
edit_subclass = section(ui, "static LRESULT CALLBACK SplitDimensionEditSubclassProc(",
                        "bool SplitDimensionFocused() const noexcept")
need("canSwitchSplitDimension" in edit_subclass and
     "IsWindowVisible(tabTarget)" in edit_subclass and
     "IsWindowEnabled(tabTarget)" in edit_subclass and
     "return DefSubclassProc(edit, message, wParam, lParam);" in edit_subclass and
     "GetNextDlgTabItem(" in edit_subclass and
     "GetKeyState(VK_SHIFT)" in edit_subclass and
     "SetFocus(next);" in edit_subclass and
     "wParam == VK_TAB && canSwitchSplitDimension" in edit_subclass,
     "Split Tab must delegate unavailable-target focus traversal and preserve IME input")
need("SplitSourceHasVerifiablePixelDimensions(&sourceReason)" in split_admission_case,
     "Split operation menu must expose the same SVG source-dimension refusal")
for source in ("src/split_detector.cpp", "src/split_session.cpp", "src/split_ui.inc"):
    need(source in cmake, f"CMake target missing {source}")

need("DetectSplitLayout(view)" in ui, "automatic split detector is not wired")
need("DetectForcedGridSplit(view, forcedRows, forcedCols)" in ui,
     "forced Rows x Cols re-detection is not wired")
need("DetectLongImageSplit(view)" in ui, "long-image re-detection is not wired")
need("DetectWideImageSplit(view)" in ui, "wide-image re-detection is not wired")
confirm_export = section(ui, "void ConfirmSplitExport()", "void HandleSplitExportReady(")
split_completion = ui[ui.index("void HandleSplitExportReady("):]
preview_rects = section(split_session, "std::vector<SplitRect> SplitSession::PreviewRects() const", "std::vector<SplitRect> SplitSession::ExportRects(")
export_rects = section(split_session, "std::vector<SplitRect> SplitSession::ExportRects(", "void SplitSession::Normalize(")
build_rects = section(split_session, "std::vector<SplitRect> BuildSplitRects(", "void SplitSession::Reset(")
need("splitSession_.PreviewRects()" in confirm_export and "splitSession_.ExportRects(1)" in confirm_export and
     "ResolveLongExportBoundaries(" not in confirm_export,
     "ConfirmSplitExport must export the already-confirmed session geometry without hidden reinterpretation")
need("TaskDialogIndirect" not in split_completion and
     "if (result->outputs.empty())" in split_completion and
     "切片导出未生成输出文件，原图已保留。" in split_completion and
     "ShowToast(message, fasticc::UiToastKind::ActionSuccess)" in split_completion and
     "原图已保留）" in split_completion and
     "lastSplitOutputPath_ = firstOutput;" in split_completion and
     "右键菜单可打开首张切片" in split_completion and
     "if (result->removeSourceAfterExport)" in split_completion and
     "RemoveSplitSourceAndOpen(*result)" in split_completion,
     "Split success must apply the pre-export source choice, retaining the first-output menu for kept sources")
need(confirm_export.index("ChooseSplitExportSource(sourcePath)") < confirm_export.index("ArmOwnerCompletionTimer()") and
     confirm_export.index("choice == SplitExportChoice::Cancel") < confirm_export.index("++splitRequestSequence_") and
     "保留原图并切割" in ui and "不保留原图并切割" in ui and
     "FileCommitTransaction::DeleteOwnedFile(expected.first, expected.second)" in main and
     "PrepareDeletedAssetUndoRecord" in main and "CanRemoveSplitSource" in main and
     "DeletePhotoAsset(exported.sourcePath" in ui,
     "Split must choose before publication, cancel without task admission, and use identity-bound removal with existing Undo")
need("if (result->removeSourceAfterExport)" in split_completion and
     "RemoveSplitSourceAndOpen(*result)" in split_completion and
     "CanRemoveSplitSource" in main and
     "if (splitRemoval)" in main and
     "FileCommitTransaction::DeleteOwnedFile(expected.first, expected.second)" in main,
     "Split removal must retain its identity-bound checkpoint/Undo path independently of native recycle")
need("NativeRecycleAvailable" in operation_gate and
     "return true;" in operation_gate and
     "NativeRecycleUnavailableReason" in operation_gate,
     "OperationGate does not declare the enabled shared native recycle capability")
need("detection_.boundaries, 0" in preview_rects and
     "detection_.boundaries, safetyInset" in export_rects and
     "const int inset = std::max(0, safetyInset);" in build_rects and
     "SplitRect rect{x.first + inset, y.first + inset, x.second - inset, y.second - inset};" in build_rects,
     "preview/export no longer share session boundaries with the required 1px safety inset")
need("const float hit = UiF(20.0f);" in ui,
     "manual-boundary wide hit target regressed")
need(re.search(r"CommitDraggedBoundary\(\s*\*splitDragBoundaryIndex_,\s*splitDragBefore_,\s*splitDragPreview_\)", ui) is not None,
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
     "manual-anchor session geometry and 1px inset regression coverage is missing")

# Split UI terminology must not expose model/AI/algorithm implementation names.
for forbidden in ("智能切图", "AI切图", "模型切图", "灰度切图"):
    need(forbidden not in ui, f"forbidden split UI term remains: {forbidden}")

if errors:
    print("SPLIT MODE CONTRACT FAILED")
    for e in errors:
        print(f"- {e}")
    sys.exit(1)
print("SPLIT MODE CONTRACT PASS")
