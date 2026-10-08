#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')
VIEWER_APP_IMPL = MAIN + '\n' + '\n'.join(
    path.read_text(encoding='utf-8-sig')
    for path in sorted((ROOT / 'src').glob('viewer_app_*.inc'))
)
EDIT_SESSION_TESTS = (ROOT / 'src/viewer_app_edit_session_tests.inc').read_text(encoding='utf-8-sig')
SESSION_H = (ROOT / 'src/edit_session.h').read_text(encoding='utf-8-sig')
SESSION_CPP = (ROOT / 'src/edit_session.cpp').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')
CORE = (ROOT / 'tools/tests/test_core.cpp').read_text(encoding='utf-8-sig')
OP_GATE = (ROOT / 'src/operation_gate.cpp').read_text(encoding='utf-8-sig')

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
for token in ('L"自动优化"', 'L"颜色调整"', 'L"裁剪"', 'L"抠像"', 'L"批注打码"'):
    assert token in body('void EnsureEditorWorkspaceControls()', 'void CreateToolbarButtons()'), token
for token in ('L"退出"', 'L"保存"', 'L"保存副本"', 'L"撤回"', 'L"重做"'):
    assert token in body('void EnsureEditorWorkspaceControls()', 'void CreateToolbarButtons()'), token
for token in ('L"曝光 0.0"', 'L"对比 0"', 'L"高光 0"', 'L"阴影 0"', 'L"色温 0"',
              'L"色调 0"', 'L"饱和 0"', 'L"H 0"', 'L"S 0"', 'L"L 0"', 'L"反相"'):
    assert token in MAIN, token
assert 'const float top = static_cast<float>(client.top) + UiF(14.0f);' in VIEWER_APP_IMPL
assert 'const WorkspaceSurface surface = ActiveWorkspaceSurface();' in MAIN
assert 'surface == WorkspaceSurface::AdvancedPreview' in MAIN
assert ('case WorkspaceSurface::Edit: mode = fasticc::ToolbarLayoutMode::Edit;' in MAIN or 'spec.mode = fasticc::ToolbarLayoutMode::Edit;' in MAIN)
assert 'surface == WorkspaceSurface::Edit ||' not in body('bool ToolbarCursorAutoHideEligible() const noexcept', 'bool ToolbarInteractionOwnsFocusOrCapture() const')

# State engine: original + independent non-destructive states and shared state history.
for token in ('AutoOptimizeState autoOptimize', 'ColorAdjustmentState color', 'MaskState mask',
              'CropTransformState crop', 'AnnotationState annotation'):
    assert token in SESSION_H, token
for token in ('bool Checkpoint(', 'bool Undo()', 'bool Redo()', 'MarkSavedState', 'HasUnsavedChanges'):
    assert token in SESSION_H, token
assert 'std::shared_ptr<std::vector<std::uint8_t>> alpha' in SESSION_H
assert 'std::vector<EditOperation> chromaOperations' in SESSION_H
assert 'AppendChromaOperation' in SESSION_H
assert 'alpha.use_count() > 1' in SESSION_CPP
assert 'RenderEditSession(' in SESSION_CPP
assert 'ApplyEditRecipe(*current, chromaRecipe' in SESSION_CPP
assert 'ApplyMaskState(*current, state.mask' in SESSION_CPP
assert 'MapRenderedPointToOriginal(' in SESSION_CPP and 'MapOriginalPointToRendered(' in SESSION_CPP

# Tool switching only deactivates/cancels transient state; it must never implicitly commit Crop.
switch = body('void DeactivateEditorTool(', 'void SelectEditTool(')
assert 'ConfirmEditorCrop' not in switch and 'Checkpoint(' not in switch
assert 'CancelEditorTransientAction();' in switch
assert 'ApplyEditRecipe' not in switch and 'SaveRenderedRecipeResult' not in switch
assert 'bool ConfirmEditorCrop()' in MAIN and 'void CancelEditorCrop()' in MAIN
assert ('ConfirmEditorCrop(); return;' in MAIN or 'ConfirmEditorCrop();' in MAIN)
assert 'editorCropConfirmButton_ = CreateOwnerButton(L"确认"' in MAIN
assert 'editorCropCancelButton_ = CreateOwnerButton(L"取消"' in MAIN
assert 'CommitEditorCropState' not in MAIN
worker = body('void StartRecipeSaveWorker()', 'void RequestRecipeSaveWorkerStop()')
assert 'result->editSessionSave' in worker
assert 'fasticc::RenderEditSession(' in worker
assert 'result->renderSourcePath' in worker
queue = body('bool QueueEditCommit(', 'bool QueueRecipeSave(')
assert 'CurrentEditSessionState()' in queue and 'editWorkspaceRuntime_.Session().Revision()' in queue
assert 'const fasticc::EditSessionState& CurrentEditSessionState() const noexcept' in MAIN
assert 'result->editSessionState = state;' in queue
assert 'result->renderSourcePath = editWorkspaceRuntime_.OriginalDiskPath();' in queue
assert 'result->editCommitRequest = request;' in queue
assert 'editCommitCoordinator_.Begin(' in queue
ready = body('void HandleRecipeSaveReady(', 'bool CurrentSaveCanOverwrite(')
assert 'editWorkspaceRuntime_.Session().MarkSavedState' in ready
assert 'editWorkspaceRuntime_.AdoptOriginalDiskPath(result->backupPath)' in ready
assert 'BeginEditWorkspaceExitAnimation();' in ready
assert 'commitRequest.exitPolicy == fasticc::EditCommitExitPolicy::ExitOnSuccess' in ready
assert 'editWorkspaceRuntime_.Session().Revision() == result->recipeRevision' in ready
assert '!editWorkspaceRuntime_.Session().HasUnsavedChanges()' in ready
assert 'commitRequest.undoPolicy == fasticc::EditCommitUndoPolicy::InstallDiskBoundary' in ready
assert 'InstallDiskCommitUndoBoundary(' in ready
assert 'case kEditorSaveCopy:' in MAIN and 'QueueEditCommit(fasticc::EditCommitRequest::SaveCopy());' in MAIN

# Mask/annotation use original-image coordinates and remain editable objects.
mouse = body('void HandleLeftButtonDown(', 'void HandleMouseMove(')
assert 'MapRenderedPointToOriginal' in mouse
assert 'StartChromaPreview(imageX, imageY, true, true, editWorkspaceRuntime_.Active())' in mouse
assert 'BeginEditorAnnotationMove' in mouse
annotation_apply = body('void ApplyCurrentRedactGesture()', 'void UndoRedactSessionStep()')
for token in ('AnnotationObject', 'MapRenderedPointToOriginal',
              'editWorkspaceRuntime_.Session().State().annotation.Add',
              'editWorkspaceRuntime_.Session().Checkpoint(L"批注打码");',
              'dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();',
              'RefreshEditSessionPreview();'):
    assert token in annotation_apply, token
assert 'AppendRecipeOperation' not in annotation_apply
assert 'editorAnnotationMoveButton_ = CreateOwnerButton(L"移动"' in MAIN
assert 'SetEditorAnnotationEffect' in MAIN and 'HitTestEditorAnnotation' in MAIN

# Redact and Chroma have one Session writer.  An entry failure must stop the
# action rather than fall through to an independent legacy recipe/history.
redact_entry = body('void EnterRedactMode()', 'void RequestCancelRedactMode()')
assert 'EnsureQuickRasterEditSession()' in redact_entry
assert 'ShowToast' in redact_entry and 'return;' in redact_entry
assert 'EnsureRecipeSource' not in redact_entry
assert 'AppendRecipeOperation' not in redact_entry
assert 'PushUndoSnapshot' not in redact_entry
redact_apply = body('void ApplyCurrentRedactGesture()', 'void UndoRedactSessionStep()')
assert 'redactSessionUsesDocument_' in redact_apply
assert 'Session().State().annotation' in redact_apply
assert 'AppendRecipeOperation' not in redact_apply

chroma_entry = body('void EnterChromaMode()', 'void ExitChromaModeDiscard()')
assert 'EnsureQuickRasterEditSession()' in chroma_entry
assert 'ShowToast' in chroma_entry and 'return;' in chroma_entry
assert 'EnsureRecipeSource' not in chroma_entry
assert 'AppendRecipeOperation' not in chroma_entry
chroma_ready = body('void HandleChromaReady(', 'void ResetEditSession()')
for token in ('fasticc::MaskState nextMask = sessionState.mask',
              'BeginChromaStateGroup', 'nextMask.AppendChromaOperation',
              'chromaOperation.chromaSample = result->sample',
              'chromaOperation.chromaMode = result->selectionMode',
              'Session().Checkpoint(', 'RefreshEditSessionPreview'):
    assert token in chroma_ready, token
assert 'MaskStateFromRenderedAlpha' not in chroma_ready
for retired in ('EnsureRecipeSource()', 'AppendRecipeOperation(operation)', 'ApplyConfirmedChromaResult'):
    assert retired not in chroma_ready, retired
assert 'chromaOperations' in EDIT_SESSION_TESTS
for token in ('captures exact crop/color/annotation input in Session',
              'preserves exact crop-space RGB/alpha pixels',
              'published PNG pixels match the immutable S1 Session render', 'late quality callback preserves clean Session state',
              'late quality callback preserves dirty Session state'):
    assert token in EDIT_SESSION_TESTS, token

# While editing, browser/global keyboard commands cannot fall through and replace the source.
if 'void HandleEditWorkspaceKeyRoute(' in MAIN:
    keys = body('void HandleEditWorkspaceKeyRoute(WPARAM key, bool control) {', 'void HandleColorSamplerKeyRoute(')
else:
    keys = body('if (editWorkspaceRuntime_.Active()) {', 'if (!colorSamplerActive_ && !ocrOverlay_.UsesSplitWorkspace() && HandleThumbnailKey(key))')
assert 'QueueEditCommit' in keys and ('RequestExitEditWorkspace' in keys or 'EscapeActionTarget::EditWorkspace' in MAIN)
assert 'if (!CurrentOperationGate().CanMutateImage().allowed) {' in keys
assert 'state.editSaveBusy = editWorkspaceRuntime_.SaveBusy();' in MAIN
assert 'if (state_.editSaveBusy) return Block(OperationGateBlock::EditSaveBusy);' in OP_GATE
assert "if (ShortcutMatches(settings_.shortcutFit, key)) { SetFitMode(); return; }" in keys
assert "if (ShortcutMatches(settings_.shortcutActual, key)) { SetActualSize(); return; }" in keys
assert "if (ShortcutMatches(settings_.shortcutFullscreen, key)) { ToggleFullscreen(); return; }" in keys
assert 'No browser/global shortcut is' in keys and keys.rstrip().endswith('}')

# C is the single ordinary crop shortcut: it selects Edit Crop and never enters the legacy WorkspaceMode::Crop path.
if 'void HandleEditWorkspaceKeyRoute(' in MAIN:
    keys = body('void HandleEditWorkspaceKeyRoute(WPARAM key, bool control) {', 'void HandleColorSamplerKeyRoute(')
else:
    keys = body('if (editWorkspaceRuntime_.Active()) {', 'if (!colorSamplerActive_ && !ocrOverlay_.UsesSplitWorkspace() && HandleThumbnailKey(key))')
assert "if (!control && key == 'C') { SelectEditTool(fasticc::EditTool::CropTransform); return; }" in keys
assert 'void EnterQuickCrop()' in MAIN and 'SelectEditTool(fasticc::EditTool::CropTransform);' in body('void EnterQuickCrop()', 'bool EnterEditWorkspace()')
assert 'void EnterQuickAutoOptimize()' in MAIN
shortcut_policy = (ROOT / 'src/settings.h').read_text(encoding='utf-8-sig')
assert "binding == MakeShortcutBinding('O')" in shortcut_policy and 'ShortcutAction::QuickAutoOptimize' in shortcut_policy
assert "binding == MakeShortcutBinding('C')" in shortcut_policy and 'ShortcutAction::QuickCrop' in shortcut_policy
assert 'case Action::QuickCrop: EnterQuickCrop();' in MAIN
assert 'case Action::QuickAutoOptimize: EnterQuickAutoOptimize();' in MAIN
if 'if (HandleConfiguredNormalShortcut(key)) return;' in MAIN:
    assert 'if (HandleConfiguredNormalShortcut(key)) return;' in MAIN
    normal_input = body('void HandleKey(WPARAM key)', 'void StartClearCachesAsync')
    assert normal_input.index('if (HandleConfiguredNormalShortcut(key)) return;') < normal_input.index('const auto fallbackContext')
else:
    assert 'if (HandleConfiguredBrowseShortcut(key, routeOwner)) return;' in MAIN
    normal_input = body('void HandleKey(WPARAM key)', 'void StartClearCachesAsync')
    assert normal_input.index('if (HandleConfiguredBrowseShortcut(key, routeOwner)) return;') < normal_input.index('const auto fallback')
assert 'QueueQuickEditSaveAndExit(QuickEditAction::Crop)' in MAIN
assert 'QueueQuickEditSaveAndExit(QuickEditAction::AutoOptimize)' in MAIN
# Auto Optimize admission is intentionally narrow: JPEG/PNG only and <= 30MP.
assert 'kAutoOptimizeMaximumPixels = 30ull * 1000ull * 1000ull' in MAIN
assert 'bool CurrentAutoOptimizeEligible(std::wstring* reason = nullptr) const' in MAIN
eligibility = body('bool CurrentAutoOptimizeEligible(', 'void EnterQuickAutoOptimize()')
for token in ('L".jpg"', 'L".jpeg"', 'L".png"', 'kAutoOptimizeMaximumPixels',
              'L"自动优化仅支持 JPG/PNG 图片"', 'L"自动优化仅支持 30MP 以内的 JPG/PNG 图片（当前 "'):
    assert token in eligibility, token
quick_auto = body('void EnterQuickAutoOptimize()', 'bool EnterEditWorkspace()')
assert 'CurrentAutoOptimizeEligible(&reason)' in quick_auto and 'ShowToast(reason, 2600u)' in quick_auto
select_tool = body('void SelectEditTool(', 'void ClearEditBrowseFrameSnapshot()')
assert 'tool == fasticc::EditTool::AutoOptimize' in select_tool
assert 'CurrentAutoOptimizeEligible(&reason)' in select_tool
assert ('SetControlEnabledIfChanged(editorToolAutoButton_, interactive && autoOptimizeEligible);' in MAIN or 'add(kEditorToolAutoOptimize, interactive && CurrentAutoOptimizeEligible(nullptr));' in MAIN)
entry = body('bool EnterEditWorkspace()', 'void LeaveEditWorkspaceNow()')
assert 'BeginToolbarContentTransition()' not in entry
assert 'BeginEditWorkspacePresentationBarrier();' in entry
assert 'CommitEditWorkspacePresentationBarrier();' in entry
assert 'kEditWorkspaceEnterVisualDurationMs = 200' in MAIN
assert 'kOperationCrop' not in MAIN
# Legacy ConfirmCrop is retained only as the Custom Compression crop authority.
legacy_crop = body('void ConfirmCrop()', 'void UpdateChromaControlTexts()')
assert 'workspaceMode_ != WorkspaceMode::Crop' in legacy_crop
assert '!customCompressionCrop_' in legacy_crop
assert 'ConfirmEditorCrop();' not in legacy_crop
editor_crop = body('bool ConfirmEditorCrop()', 'void CancelEditorCrop()')
assert 'next.scale = 1.0;' in editor_crop
assert 'ReadCropScaleFactor' not in editor_crop
assert 'ConfirmLargeCropScalePrompt' not in editor_crop
assert 'ResolveEditRecipeDimensions' in editor_crop

# Immediate Ctrl+I is a semantic toggle owned by the active DocumentSession. It
# must retain the source guard and dirty/history behavior without reintroducing
# the retired image-pointer or legacy recipe toggle writer.
invert = body('void InvertCurrentImage()', 'void ApplyDetectedEditors(')
for token in (
        'if (!editWorkspaceRuntime_.Session().Active() && !EnsureQuickRasterEditSession()) return;',
        'SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())',
        'editWorkspaceRuntime_.Session().State().color.invert',
        'editWorkspaceRuntime_.Session().Checkpoint(L"反相");',
        'dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();',
        'RefreshEditSessionPreview();'):
    assert token in invert, token
for retired in ('EditOperationKind::Invert', 'AppendRecipeOperation',
                'RestoreSnapshot', 'invertToggle', 'DisarmInvertToggle'):
    assert retired not in invert, retired

# The controlled production route proves that two inversions create two Session
# checkpoints, keep the dirty crop branch, and round-trip through ViewerApp
# Undo/Redo. Keep this behavior contract adjacent to the production entrypoint.
assert EDIT_SESSION_TESTS.count('InvertCurrentImage();') >= 4
for token in (
        'quick invert writes Session color state',
        'two quick inverts restore color while retaining crop edits',
        'production Undo restores first invert',
        'production Redo restores second invert',
        'UndoEditSessionState();', 'RedoEditSessionState();',
        'Session().HasUnsavedChanges() && dirty_'):
    assert token in EDIT_SESSION_TESTS, token

# Annotation move has explicit commit/cancel paths; capture loss must cancel instead of checkpointing.
assert 'void ConfirmEditorAnnotationMove()' in MAIN
assert 'void CancelEditorAnnotationMove()' in MAIN
capture = body('case WM_CAPTURECHANGED:', 'case WM_CLOSE:') + body('void CancelPointerInteraction() noexcept', 'bool DispatchPointerInteractionMove(')
assert 'CancelEditorAnnotationMove();' in capture and 'ConfirmEditorAnnotationMove();' not in capture

# Build/test integration protects the new core.
assert 'src/edit_session.cpp' in CMAKE
assert (ROOT / 'src/edit_session.h').is_file()
assert 'TestEditSessionStateEngine();' in CORE

print('PASS: non-destructive EditSession workspace contract')
