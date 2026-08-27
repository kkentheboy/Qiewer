#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8-sig")
AI_WINDOW = (ROOT / "external/AiElementEdit/src/ai_element_edit_window.cpp").read_text(encoding="utf-8-sig")

def block(start: str, end: str) -> str:
    a = MAIN.index(start)
    b = MAIN.index(end, a + len(start))
    return MAIN[a:b]

thumb = block("std::wstring CachedThreeLineThumbnailLabel(", "void DrawThumbnailCardLabel(")
draw = block("void DrawThumbnailCardLabel(", "void DrawThumbnailGridScrollbar(")
assert "thumbnailDisplayLabelCache_.find(key)" in thumb
assert "kThumbnailDisplayLabelCacheLimit = 1536u" in thumb
assert "thumbnailDisplayLabelCache_.clear();" in thumb
assert "CachedThreeLineThumbnailLabel(label, width, threeLineFontSize)" in draw
assert "BuildThreeLineThumbnailLabel(label, width, fontSize)" not in draw

compare_helpers = block("bool ComparePaneExplicitThumbnailBrowser(", "bool CompareThumbnailBrowserTransitionAnimating(")
compare_draw = block("void DrawCompareView()", "bool EnsureChromaCheckerBrush()")
assert "CompareFamilyLookupPendingForPane" in compare_helpers
assert "!CompareFamilyLookupPendingForPane(pane) && ComparePaneIsEmptyReplaceable(pane)" in compare_helpers
assert "ComparePaneShowsThumbnailBrowser(pane)" in compare_draw
assert 'L"正在查找版本…"' in compare_draw
assert "(ComparePaneExplicitThumbnailBrowser(pane) || ComparePaneIsEmptyReplaceable(pane))" not in compare_draw

prepared = block("void HandleEditWorkspacePrepared(", "void LeaveEditWorkspaceNow()")
assert "const float widthRatio" in prepared
assert "actualZoom_ = std::clamp(actualZoom_ * widthRatio, 0.01f, 64.0f);" in prepared
assert "zoomTarget_ = std::clamp(zoomTarget_ * widthRatio, 0.01f, 64.0f);" in prepared
assert "ClampPan();" in prepared

restore = block("bool RestoreEditBrowseFrameForExit()", "void CancelEditWorkspacePreparation()")
leave = block("void LeaveEditWorkspaceNow()", "void BeginEditWorkspaceExitAnimation()")
begin_exit = block("void BeginEditWorkspaceExitAnimation()", "void RequestExitEditWorkspace()")
assert "if (!replacement)" in restore and "return false;" in restore
assert "editBrowseFrameRestoredForExit_ = true;" in restore and "return true;" in restore
assert "const bool reloadAfterExit = editBrowseReloadAfterExit_;" in leave
assert "if (reloadAfterExit || !browseFrameRestored)" in leave
assert "LoadCurrent();" in leave
assert "if (editBrowseReloadAfterExit_)" in begin_exit
assert "LeaveEditWorkspaceNow();" in begin_exit

ready = block("void HandleRecipeSaveReady(", "bool CurrentSaveCanOverwrite(")
assert "displayedSourceIdentity_ = editSessionSourceIdentity_;" in ready
assert "displayedSourceIdentityPath_ = result->sourcePath;" in ready
assert "if (result->cropOutput)" in ready
assert "editBrowseReloadAfterExit_ = true;" in ready
assert "CaptureEditBrowseFrameSnapshot(true);" in ready
assert "CaptureEditBrowseFrameSnapshot(false);" not in ready
assert "SamePath(result->path, editSessionSourcePath_)" in prepared

toolbar_layout = block("void LayoutToolbarButtons()", "void AdvanceEdgeCompareAnimations()")
assert "if (AiElementEditActive() || PsdQuickEditActive())" in toolbar_layout
assert "finishLayout();" in toolbar_layout

embedded_preview = block("bool CaptureEmbeddedEditorPreview", "bool AiElementEditActive()")
assert "currentImage_->displayPixels" in embedded_preview
assert "StretchDIBits" in embedded_preview
assert "BitBlt(" not in embedded_preview

ai_entry = block("void EnterAiElementEdit()", "void HandleAiPhotoshopSend")
assert "CaptureEmbeddedEditorPreview" not in ai_entry
assert "hostPreviewBgra" not in ai_entry
assert "RDW_ALLCHILDREN" in ai_entry
assert "RDW_UPDATENOW" in ai_entry
assert "s->hostPreviewFallbackActive = false" in AI_WINDOW
assert "AI 元素已读取 · 正在渲染 PDF 画板" in AI_WINDOW

parameter_scrub = block("void UpdateEditorParameterScrub(int x)", "void EndEditorParameterScrub")
parameter_end = block("void EndEditorParameterScrub", "void StepEditorParameter")
assert "SetEditorParameterValue(editorParameterScrubKind_, editorParameterScrubStartValue_ + pixel * scale, false);" in parameter_scrub
assert "RDW_UPDATENOW" in parameter_scrub
assert "kEditorParameterPreviewTimerId" in parameter_scrub
assert "KillTimer(hwnd_, kEditorParameterPreviewTimerId);" in parameter_end
assert "RefreshEditSessionPreview();" in parameter_end

history_draw = block("void DrawEditorWorkspaceChrome()", "void DrawToolbarSnapshotBitmap")
assert "PushAxisAlignedClip(panel" in history_draw and "PopAxisAlignedClip();" in history_draw

chroma_tolerance = block("void SetChromaToleranceValue", "void ReadChromaTolerance")
assert 'L"容差 " + std::to_wstring(value)' in chroma_tolerance

select_tool = block("void SelectEditTool", "void ClearEditBrowseFrameSnapshot")
assert "SetHoveredButton(nullptr);" in select_tool
assert "editorToolAutoButton_" in select_tool and "RedrawWindow(control" in select_tool
print("PASS: Qiewer 4.5.126 audit fixes contract")
