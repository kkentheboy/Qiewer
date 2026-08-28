#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')
VIEWER_APP_IMPL = MAIN + '\n' + '\n'.join(
    path.read_text(encoding='utf-8-sig')
    for path in sorted((ROOT / 'src').glob('viewer_app_*.inc'))
)
SESSION_H = (ROOT / 'src/edit_session.h').read_text(encoding='utf-8-sig')
SESSION_CPP = (ROOT / 'src/edit_session.cpp').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')
CORE = (ROOT / 'tools/tests/test_core.cpp').read_text(encoding='utf-8-sig')

def body(signature: str, next_signature: str | None = None) -> str:
    start = MAIN.find(signature)
    assert start >= 0, signature
    if next_signature:
        end = MAIN.find(next_signature, start + len(signature))
        assert end > start, next_signature
        return MAIN[start:end]
    return MAIN[start:]

# Normal browsing IA: two explicit entry points.
assert 'operationsButton_ = CreateOwnerButton(L"工具", kButtonOperations' in MAIN
assert 'autoOptimizeButton_ = CreateOwnerButton(L"编辑", kButtonAutoOptimize' in MAIN
ops = body('void ShowOperationsMenu()', 'void ShowComparePaneContextMenu(')
for token in ('add(kOperationCompare, L"对比")', 'add(kOperationSplit, L"切割拼图")',
              'add(kOperationCompress, L"快速压缩")', 'add(kOperationCustomCompress, L"自定义压缩")',
              'add(kOperationOcr, L"文字识别")'):
    assert token in ops, token
for retired_from_tools in ('kOperationCrop', 'kOperationInvert', 'kOperationRedact', 'kOperationChroma'):
    assert retired_from_tools not in ops, retired_from_tools

# Edit workspace owns five tool states, top options and session-level bottom controls.
for token in ('L"自动优化"', 'L"颜色调整"', 'L"裁剪缩放"', 'L"抠像"', 'L"批注打码"'):
    assert token in body('void EnsureEditorWorkspaceControls()', 'void CreateToolbarButtons()'), token
for token in ('L"退出"', 'L"保存"', 'L"保存副本"', 'L"撤回"', 'L"重做"'):
    assert token in body('void EnsureEditorWorkspaceControls()', 'void CreateToolbarButtons()'), token
for token in ('L"曝光 0.0"', 'L"对比 0"', 'L"高光 0"', 'L"阴影 0"', 'L"色温 0"',
              'L"色调 0"', 'L"饱和 0"', 'L"H 0"', 'L"S 0"', 'L"L 0"', 'L"反相"'):
    assert token in MAIN, token
assert 'const float top = static_cast<float>(client.top) + UiF(14.0f);' in VIEWER_APP_IMPL
assert 'const WorkspaceSurface surface = ActiveWorkspaceSurface();' in MAIN
assert 'surface == WorkspaceSurface::AdvancedPreview' in MAIN
assert 'case WorkspaceSurface::Edit: mode = fasticc::ToolbarLayoutMode::Edit;' in MAIN
assert 'surface == WorkspaceSurface::Edit ||' not in body('bool ToolbarCursorAutoHideEligible() const noexcept', 'bool ToolbarInteractionOwnsFocusOrCapture() const')

# State engine: original + independent non-destructive states and shared state history.
for token in ('AutoOptimizeState autoOptimize', 'ColorAdjustmentState color', 'MaskState mask',
              'CropTransformState crop', 'AnnotationState annotation'):
    assert token in SESSION_H, token
for token in ('bool Checkpoint(', 'bool Undo()', 'bool Redo()', 'MarkSavedState', 'HasUnsavedChanges'):
    assert token in SESSION_H, token
assert 'std::shared_ptr<std::vector<std::uint8_t>> alpha' in SESSION_H
assert 'alpha.use_count() > 1' in SESSION_CPP
assert 'RenderEditSession(' in SESSION_CPP
assert 'MapRenderedPointToOriginal(' in SESSION_CPP and 'MapOriginalPointToRendered(' in SESSION_CPP

# Tool switching commits state only; save is the only full-resolution flatten path.
switch = body('void ClearEditorToolTransientState()', 'void SelectEditTool(')
assert 'CommitEditorCropState();' in switch
assert 'ApplyEditRecipe' not in switch and 'SaveRenderedRecipeResult' not in switch
worker = body('void StartRecipeSaveWorker()', 'void RequestRecipeSaveWorkerStop()')
assert 'result->editSessionSave' in worker
assert 'fasticc::RenderEditSession(' in worker
assert 'result->renderSourcePath' in worker
queue = body('bool QueueEditSessionSave(', 'bool QueueRecipeSave(')
assert 'editWorkspaceRuntime_.Session().State()' in queue and 'editWorkspaceRuntime_.Session().Revision()' in queue
assert 'result->editSessionState = state;' in queue
assert 'result->renderSourcePath = editWorkspaceRuntime_.OriginalDiskPath();' in queue
ready = body('void HandleRecipeSaveReady(', 'bool CurrentSaveCanOverwrite(')
assert 'editWorkspaceRuntime_.Session().MarkSavedState' in ready
assert 'editWorkspaceRuntime_.AdoptOriginalDiskPath(result->backupPath)' in ready
assert 'BeginEditWorkspaceExitAnimation();' in ready

# Mask/annotation use original-image coordinates and remain editable objects.
mouse = body('void HandleLeftButtonDown(', 'void HandleMouseMove(')
assert 'MapRenderedPointToOriginal' in mouse
assert 'StartChromaPreview(imageX, imageY, true, true, editWorkspaceRuntime_.Active())' in mouse
assert 'BeginEditorAnnotationMove' in mouse
annotation_apply = body('void ApplyCurrentRedactGesture()', 'void UndoRedactSessionStep()')
assert 'AnnotationObject' in annotation_apply and 'MapRenderedPointToOriginal' in annotation_apply
assert 'editorAnnotationMoveButton_ = CreateOwnerButton(L"移动"' in MAIN
assert 'SetEditorAnnotationEffect' in MAIN and 'HitTestEditorAnnotation' in MAIN

# While editing, browser/global keyboard commands cannot fall through and replace the source.
keys = body('if (editWorkspaceRuntime_.Active()) {', '// H is a true hold preview in Compare')
assert 'QueueEditSessionSave' in keys and 'RequestExitEditWorkspace' in keys
assert 'No browser/global shortcut is' in keys and keys.rstrip().endswith('}')

# Build/test integration protects the new core.
assert 'src/edit_session.cpp' in CMAKE
assert (ROOT / 'src/edit_session.h').is_file()
assert 'TestEditSessionStateEngine();' in CORE

print('PASS: non-destructive EditSession workspace contract')
