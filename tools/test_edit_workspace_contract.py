#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body, read_viewer_app_source

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
VIEWER_APP_IMPL = read_viewer_app_source(ROOT, include=lambda path: path.name.startswith('viewer_app_'))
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
for token in ('add(kOperationCompare, L"对比")', 'add(kOperationSplit, L"切割图片")',
              'add(kOperationCollage, L"拼合图片")',
              'add(kOperationCompress, L"快速压缩")', 'ContextPopupItem{kOperationBatchConvert, L"转换磁盘文件", true, false}',
              'add(kOperationOcr, L"文字识别")'):
    assert token in ops, token
assert 'kOperationCustomCompress' not in ops
for retired_from_tools in ('kOperationCrop', 'kOperationInvert', 'kOperationRedact', 'kOperationChroma'):
    assert retired_from_tools not in ops, retired_from_tools

# Edit workspace owns five tool states, top options and session-level bottom controls.
for token in ('L"自动优化"', 'L"颜色调整"', 'L"裁剪"', 'L"抠像"', 'L"批注打码"'):
    assert token in body('void EnsureEditorWorkspaceControls()', 'void CreateToolbarButtons()'), token
editor_controls = body('void EnsureEditorWorkspaceControls()', 'void CreateToolbarButtons()')
for token in ('L"保存"', 'L"保存副本"', 'L"撤回"', 'L"重做"'):
    assert token in editor_controls, token
# Exit/recovery are shared lazy controls; their text/IDs remain explicit in
# the helper so this contract still covers the actual Full-only HWND boundary.
assert 'EnsureEditorExitControl();' in editor_controls
assert 'EnsureEditorRecoveryControl();' in editor_controls
assert 'CreateOwnerButton(L"退出", kEditorExit' in VIEWER_APP_IMPL
for token in ('L"曝光 0.0"', 'L"对比 0"', 'L"高光 0"', 'L"阴影 0"', 'L"色温 0"',
              'L"色调 0"', 'L"饱和 0"', 'L"H 0"', 'L"S 0"', 'L"L 0"', 'L"反相"'):
    assert token in MAIN, token
# Full editor geometry is now derived by the shared pure layout helper.  Keep
# the contract tied to the owner-visible surfaces rather than the retired
# hard-coded top/width equations.
assert 'BuildEditorShellLayout' in VIEWER_APP_IMPL
assert 'CurrentEditorShellLayout().rail' in VIEWER_APP_IMPL
assert 'EditorInspectorSurfaceVisible() ? EditorRect(CurrentEditorShellLayout().inspectorViewport)' in VIEWER_APP_IMPL
assert 'const WorkspaceSurface surface = ActiveWorkspaceSurface();' in MAIN
assert 'surface == WorkspaceSurface::AdvancedPreview' in MAIN
assert ('spec.mode = EditorInspectorSurfaceVisible() ? fasticc::ToolbarLayoutMode::Edit : '
        'fasticc::ToolbarLayoutMode::QuickOverlay;' in MAIN)
assert 'return FullEditorVisible() || QuickResizeInspectorVisible();' in VIEWER_APP_IMPL
assert 'return QueueQuickEditSaveAndExit(QuickEditAction::Resize);' in MAIN
assert 'surface == WorkspaceSurface::Edit ||' not in body('bool ToolbarCursorAutoHideEligible() const noexcept', 'bool ToolbarInteractionOwnsFocusOrCapture() const')

# Ready native editors own the footer. Keep the host exit only during PSD prepare
# so resize/state refresh cannot resurrect a second overlapping exit command.
footer_owner = body('bool ExternalEditorOwnsFooter() const noexcept', 'fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec() const')
assert 'AiElementEditActive()' in footer_owner
assert '(PsdQuickEditActive() && !psdQuickEditPendingReady_)' in footer_owner
quick_layout = MAIN[MAIN.index('if (toolbarMode == fasticc::ToolbarLayoutMode::QuickEdit) {'):]
quick_layout = quick_layout[:quick_layout.index('if (toolbarMode == fasticc::ToolbarLayoutMode::Ocr) {')]
assert 'show(editorExitButton_, hostExitVisible)' in quick_layout
assert 'hostExitVisible = !ExternalEditorOwnsFooter()' in quick_layout
assert 'if (!snapshotControls && hostExitVisible && editorExitButton_' in quick_layout
assert 'if (!ExternalEditorOwnsFooter()) add(kEditorExit);' in MAIN
ready = body('case qiewer::psdedit::kMessageQuickEditReady:', 'case qiewer::psdedit::kMessageQuickEditClosed:')
assert 'SetWindowPos(editorExitButton_' not in ready
ai_enter = body('void EnterAiElementEdit()', 'void HandleAiPhotoshopSend(')
assert 'SetWindowPos(editorExitButton_' not in ai_enter
psd_enter = body('void EnterPsdQuickEdit()', 'void ShowImageContextMenu(')
assert 'psdQuickEditPendingReady_ = true;' in psd_enter
assert 'SetWindowPos(editorExitButton_' in psd_enter
assert 'qiewer::psdedit::RequestClose(psdQuickEditWindow_)' in MAIN
assert 'qiewer::aiedit::RequestClose(aiElementEditWindow_)' in MAIN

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
assert 'bool ConfirmEditorCrop()' in MAIN and 'void CancelEditorCrop(' in MAIN
assert ('ConfirmEditorCrop(); return;' in MAIN or 'ConfirmEditorCrop();' in MAIN)
assert 'editorCropConfirmButton_ = CreateOwnerButton(L"确认"' in MAIN
assert 'editorCropCancelButton_ = CreateOwnerButton(L"取消"' in MAIN
assert 'CommitEditorCropState' not in MAIN
render_payload = body('bool RenderRecipeSavePayload(', 'void StartRecipeSaveWorker()')
worker = body('void StartRecipeSaveWorker()', 'void RequestRecipeSaveWorkerStop()')
assert 'RenderRecipeSavePayload(' in worker
assert 'result.editSessionSave' in render_payload
assert 'fasticc::RenderEditSession(' in render_payload
assert 'result.renderSourcePath' in render_payload
queue = body('bool QueueEditCommit(', 'bool QueueRecipeSave(')
assert ('CurrentEditSessionState()' in queue and
        'editWorkspaceRuntime_.Session().CaptureSnapshot()' in queue and
        ('editWorkspaceRuntime_.Session().Revision()' in queue or 'sessionSnapshot.revision' in queue))
assert 'const fasticc::EditSessionState& CurrentEditSessionState() const noexcept' in MAIN
assert 'result->editSessionState = state;' in queue
assert 'result->editSessionSnapshot = sessionSnapshot;' in queue
assert 'result->renderSourcePath = editWorkspaceRuntime_.OriginalDiskPath();' in queue
assert 'result->editCommitRequest = request;' in queue
assert 'editCommitCoordinator_.Prepare(' in queue
assert 'TryPublishRecipeSaveAdmission(' in queue
assert 'editCommitCoordinator_.PublishPrepared(std::move(ticket));' in queue
ready = body('void HandleRecipeSaveReady(', 'bool CurrentSaveCanOverwrite(')
assert 'editWorkspaceRuntime_.Session().MarkSavedState' in ready
assert 'editWorkspaceRuntime_.AdoptOriginalDiskPath(result->backupPath)' in ready
assert 'BeginEditWorkspaceExitAnimation();' in ready
assert 'commitRequest.exitPolicy == fasticc::EditCommitExitPolicy::ExitOnSuccess' in ready
assert 'editWorkspaceRuntime_.Session().Revision() == result->recipeRevision' in ready
assert '!editWorkspaceRuntime_.Session().HasUnsavedChanges()' in ready
assert 'commitRequest.undoPolicy == fasticc::EditCommitUndoPolicy::InstallDiskBoundary' in ready
assert 'InstallDiskCommitUndoBoundary(' in ready
assert 'case kEditorSaveCopy:' in MAIN and 'PromptAndQueueEditSaveCopy();' in MAIN
prompt_save_copy = body('bool PromptAndQueueEditSaveCopy()', 'fasticc::EditCommitRequest MakeSessionSaveCommitRequest(')
assert 'fasticc::EditCommitRequest::SaveCopy()' in prompt_save_copy and 'QueueEditCommit(request)' in prompt_save_copy

# Mask/annotation use original-image coordinates and remain editable objects.
mouse = body('void HandleLeftButtonDown(', 'void HandleMouseMove(')
assert 'MapRenderedPointToOriginal' in mouse
assert 'StartChromaPreview(imageX, imageY, true, true, editWorkspaceRuntime_.Active())' in mouse
assert 'BeginEditorAnnotationMove' in mouse
annotation_build = body('BuildCurrentAnnotationGestureObject() {', 'void ApplyCurrentRedactGesture()')
annotation_apply = body('void ApplyCurrentRedactGesture()', 'void UndoRedactSessionStep()')
# The preview and commit share the same checked projection. Only the commit
# may write to the live Session, after the optional object was accepted.
def check_ordered_tokens(source: str, *tokens: str) -> None:
    compact = ''.join(source.split())
    cursor = 0
    for token in tokens:
        needle = ''.join(token.split())
        start = compact.find(needle, cursor)
        assert start >= 0, token
        cursor = start + len(needle)

check_ordered_tokens(annotation_build, 'AnnotationObject object;', 'EditorAnnotationProjection(&source)',
                     'if (!map.valid) return std::nullopt;', 'map.Unproject(p.u,p.v)',
                     'if (!q) return std::nullopt;',
                     'object.points.push_back({static_cast<float>(q->x),static_cast<float>(q->y)});',
                     'return object;')
check_ordered_tokens(annotation_apply, 'auto object = BuildCurrentAnnotationGestureObject();',
                     'if (!object) return;', 'editWorkspaceRuntime_.Session().State().annotation.Add(std::move(*object));',
                     'editWorkspaceRuntime_.Session().Checkpoint(L"批注打码");',
                     'dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();', 'RefreshEditSessionPreview();')
assert 'Session().State()' not in annotation_build and 'Checkpoint(' not in annotation_build
for section in (annotation_build, annotation_apply):
    assert 'MapRenderedPointToOriginal' not in section
    assert 'AppendRecipeOperation' not in section
assert 'SetControlTextIfChanged(editorAnnotationMoveButton_,' in VIEWER_APP_IMPL
for label in ('移动对象', '画笔', '矩形', '套索', '橡皮擦'):
    assert f'L"{label}")' in VIEWER_APP_IMPL
assert 'HasErasableEditorAnnotations()' in MAIN
check_ordered_tokens(body('void EndRedactGesture(', 'bool BeginRedactRightLoopGesture('),
                     'auto hits = std::move(editorAnnotationEraserPendingIds_);',
                     'if (valid) CommitEditorAnnotationEraseHits(hits, version);')
assert 'UpdateAnnotationToolTooltip(redactBrushButton_' in VIEWER_APP_IMPL
assert 'UpdateAnnotationToolTooltip(redactFillButton_' in VIEWER_APP_IMPL
assert 'void UpdateAnnotationToolButtonCaptions()' in VIEWER_APP_IMPL
assert 'UpdateAnnotationToolButtonCaptions();' in VIEWER_APP_IMPL
annotation_marker = VIEWER_APP_IMPL.index('// PR01_MOVED: SetRedactTool')
annotation_caption_helper = VIEWER_APP_IMPL.index('void UpdateAnnotationToolButtonCaptions()')
annotation_set_tool = VIEWER_APP_IMPL.index('void SetRedactTool(')
assert annotation_caption_helper < annotation_marker < annotation_set_tool
annotation_caption_body = VIEWER_APP_IMPL[annotation_caption_helper:annotation_marker]
assert '✓' not in annotation_caption_body
for control in ('redactRectButton_', 'redactLassoButton_', 'redactBrushButton_', 'redactEraserButton_', 'editorAnnotationMoveButton_'):
    assert f'SetControlTextIfChanged({control},' in annotation_caption_body
assert 'const bool drawing = !editorAnnotationMoveMode_ && !editorAnnotationEraserMode_;' in MAIN
annotation_control_lookup = VIEWER_APP_IMPL[VIEWER_APP_IMPL.index('HWND EditorControlForInspectorAction('):]
for tool in ('Rect', 'Lasso', 'Brush', 'Eraser', 'Move'):
    start = annotation_control_lookup.index(f'case EditorInspectorActionId::Annotation{tool}:')
    end = annotation_control_lookup.index('case EditorInspectorActionId::', start + 5)
    assert 'SetControlTextIfChanged' not in annotation_control_lookup[start:end]
annotation_tooltip_update = (ROOT / 'src/viewer_app_edit.inc').read_text(encoding='utf-8-sig')
annotation_tooltip_update = annotation_tooltip_update[
    annotation_tooltip_update.index('void UpdateAnnotationToolTooltip('):
    annotation_tooltip_update.index('HWND EditorControlForInspectorAction(')]
assert 'TTM_GETTOOLINFOW' in annotation_tooltip_update
assert 'TTM_GETTEXTW, std::size(currentText)' in annotation_tooltip_update
assert 'std::wcscmp(currentText, text)' in annotation_tooltip_update
assert 'std::wcscmp(tool.lpszText, text)' not in annotation_tooltip_update
assert 'TTM_UPDATETIPTEXTW' in annotation_tooltip_update
assert 'AddToolbarTooltip(control, text);' in annotation_tooltip_update
assert 'TTM_ADDTOOLW' not in annotation_tooltip_update
annotation_set_tool_body = VIEWER_APP_IMPL[
    annotation_set_tool:VIEWER_APP_IMPL.index('// PR01_MOVED: EnsureRedactBrushPreviewPoint', annotation_set_tool)]
assert 'const bool leavingMoveMode = editorAnnotationMoveMode_;' in annotation_set_tool_body
assert 'CancelEditorAnnotationMove();' in annotation_set_tool_body
assert 'editorAnnotationMoveMode_ = false;' in annotation_set_tool_body
assert 'editorAnnotationSelectedId_ = 0u;' in annotation_set_tool_body
assert 'if (redactTool_ == tool && !leavingMoveMode && !leavingEraserMode)' in annotation_set_tool_body
assert annotation_set_tool_body.index('CancelEditorAnnotationMove();') < annotation_set_tool_body.index('redactTool_ = tool;')
assert annotation_set_tool_body.index('if (redactGestureActive_) ClearRedactGesture(false);') < annotation_set_tool_body.index('redactTool_ = tool;')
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
assert 'QueueInteractiveEditorSave' in keys and ('RequestExitEditWorkspace' in keys or 'EscapeActionTarget::EditWorkspace' in MAIN)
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
assert "if (ShortcutMatchesWithControl(settings_.shortcutQuickCrop, key, control)) {\n            SelectEditTool(fasticc::EditTool::CropTransform);\n            return;\n        }" in keys or \
       "SelectEditTool(fasticc::EditTool::CropTransform)" in keys
assert 'void EnterQuickCrop()' in MAIN and 'SelectEditTool(fasticc::EditTool::CropTransform);' in body('void EnterQuickCrop()', 'bool EnterEditWorkspace(')
assert 'QuickAutoOptimize' not in MAIN
shortcut_policy = (ROOT / 'src/settings.h').read_text(encoding='utf-8-sig')
assert "binding == MakeShortcutBinding('O')" not in shortcut_policy and 'QuickAutoOptimize' not in shortcut_policy
assert "shortcutQuickCrop = MakeShortcutBinding('C')" in shortcut_policy
assert 'ShortcutAction::QuickCrop, &AppSettings::shortcutQuickCrop' in shortcut_policy
assert 'case Action::QuickCrop: EnterQuickCrop();' in MAIN
if 'if (HandleConfiguredNormalShortcut(key)) return;' in MAIN:
    assert 'if (HandleConfiguredNormalShortcut(key)) return;' in MAIN
    normal_input = body('void HandleKey(WPARAM key)', 'void StartClearCachesAsync')
    assert normal_input.index('if (HandleConfiguredNormalShortcut(key)) return;') < normal_input.index('const auto fallbackContext')
else:
    assert 'if (HandleConfiguredBrowseShortcut(key, routeOwner)) return;' in MAIN
    normal_input = body('void HandleKey(WPARAM key)', 'void StartClearCachesAsync')
    assert normal_input.index('if (HandleConfiguredBrowseShortcut(key, routeOwner)) return;') < normal_input.index('const auto fallback')
assert 'QueueQuickEditSaveAndExit(QuickEditAction::Crop)' in MAIN
assert 'QueueQuickEditSaveAndExit(QuickEditAction::AutoOptimize)' not in MAIN
# Auto Optimize admission is intentionally narrow: JPEG/PNG only and <= 30MP.
assert 'kAutoOptimizeMaximumPixels = 30ull * 1000ull * 1000ull' in MAIN
assert 'bool CurrentAutoOptimizeEligible(std::wstring* reason = nullptr) const' in MAIN
eligibility = body('bool CurrentAutoOptimizeEligible(', 'void BeginEditWorkspacePresentationBarrier()')
for token in ('fasticc::IsJpegFamilyExtension(extension)', 'L".png"', 'kAutoOptimizeMaximumPixels',
              'L"自动优化仅支持 JPG/PNG 图片"', 'L"自动优化仅支持 30MP 以内的 JPG/PNG 图片（当前 "'):
    assert token in eligibility, token
select_tool = body('void SelectEditTool(', 'void ClearEditBrowseFrameSnapshot()')
assert 'tool == fasticc::EditTool::AutoOptimize' in select_tool
assert 'CurrentAutoOptimizeEligible(&reason)' in select_tool
assert 'if (!keepQuickAction && !FullEditorVisible()) BeginToolbarContentTransition();' in select_tool
assert ('SetControlEnabledIfChanged(editorToolAutoButton_, interactive && autoOptimizeEligible);' in MAIN or 'add(kEditorToolAutoOptimize, interactive && CurrentAutoOptimizeEligible(nullptr));' in MAIN)
entry = body('bool EnterEditWorkspace(', 'void LeaveEditWorkspaceNow()')
assert 'BeginToolbarContentTransition()' not in entry
assert 'BeginEditWorkspacePresentationBarrier();' in entry
assert 'CommitEditWorkspacePresentationBarrier();' in entry
assert 'bool quickOverlay = false' in entry
assert 'EditorPresentation::QuickOverlay' in entry
assert 'if (!quickOverlay && !FullEditorVisible()) return PromoteQuickEditor();' in entry
assert 'kEditWorkspaceEnterVisualDurationMs = 200' in MAIN
assert 'kOperationCrop' not in MAIN
# Legacy ConfirmCrop is retained only as a fallback crop exit authority.
legacy_crop = body('void ConfirmCrop()', 'void UpdateChromaControlTexts()')
assert 'CancelCropMode(true);' in legacy_crop
assert 'ConfirmEditorCrop();' not in legacy_crop
editor_crop = body('bool ConfirmEditorCrop()', 'void CancelEditorCrop(')
crop_proposal = body('fasticc::CropTransformState EditorCropOverlayProposal()', 'fasticc::RecipeDimensions CropSelectionLogicalDimensions()')
assert 'next.scale = 1.0;' in crop_proposal and 'EditorCropOverlayProposal()' in editor_crop
assert 'ReadCropScaleFactor' not in editor_crop
assert 'ConfirmLargeCropScalePrompt' not in editor_crop
assert 'ProjectCanvasCropDraft' in editor_crop and 'EditorTransformGroupSourceDimensions()' in editor_crop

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

# Crop Inspector orientation must remain temporary until the shared commit.
flip_draft = body('bool SetEditorCropDraftFlips(', 'void ToggleEditorCropFlip(')
assert 'BeginCanvasTransformDraft()' in flip_draft
assert 'editorCanvasTransformDraft_->crop.flipHorizontal' in flip_draft
assert 'CancelRestoreRequest()' in flip_draft
assert 'Checkpoint(' not in flip_draft and '.State().crop' not in flip_draft
assert 'CommitCanvasTransformDraft(*draft' in editor_crop
assert 'EditorCropOrientation()' in crop_proposal and 'EditorCropOverlayProposal()' in editor_crop
assert 'ResetEditorCropDraft();' in VIEWER_APP_IMPL

# 02A: crop hints must use committed source-canvas dimensions, not proxy pixels.
quick_hint_start = MAIN.index('D2D1_RECT_F DrawQuickCropModeHint()')
quick_hint_end = MAIN.index('const RECT viewport = OverlaySafeViewportRect()', quick_hint_start)
assert 'CropSelectionLogicalDimensions()' in MAIN[quick_hint_start:quick_hint_end]
crop_confirm = body('bool ConfirmEditorCrop()', 'void CancelEditorCrop(')
assert 'keepFullEditorCropContext' in crop_confirm
assert 'fasticc::EditTool::CropTransform' in crop_confirm
assert '裁剪已确认' in crop_confirm
assert 'CropAspectPreset::FourFive' in MAIN
assert 'kButtonCropAspectFourFive' in MAIN
assert 'std::array<CropAspectPreset, 9>' in MAIN
assert 'quickCropSourceDimensions.width == 3600u' in CORE
assert 'NormalizeEditedJpegMetadata(path' in MAIN



# 02A #5: a focused native trackbar must forward the configured original/result
# and undo/redo shortcuts to the editor owner, while key-up remains paired with the key-down.
assert 'ShortcutMatches(app->settings_.shortcutEditToggleOriginal, wParam)' in VIEWER_APP_IMPL
assert 'ShortcutMatchesWithControl(app->settings_.shortcutUndo, wParam, controlDown)' in VIEWER_APP_IMPL
assert 'MatchesEditRedo(wParam, controlDown)' in VIEWER_APP_IMPL
assert 'message == WM_KEYUP && app->editOriginalActiveKey_ != 0' in VIEWER_APP_IMPL
assert 'app->editOriginalActiveKey_ == wParam' in VIEWER_APP_IMPL
assert 'SendMessageW(app->hwnd_, message, wParam, lParam)' in VIEWER_APP_IMPL

# 02A #8: the pencil/edit action must describe the editor, not auto-optimization.
TOOLTIP_CATALOG = (ROOT / 'src' / 'tooltip_catalog.cpp').read_text(encoding='utf-8')
assert '打开 Qiewer 内置编辑器。' in TOOLTIP_CATALOG

# Width/height scrubbing must preserve accepted frame identity and bypass the
# expensive render lane when a valid presentation-only projection is available.
canvas_scrub = body('std::optional<CanvasScrubProjection> CurrentCanvasScrubProjection()', 'void RecordCanvasPresentedFrame(')
for token in ('editorCanvasPresentedImage_.lock() != currentImage_', 'ContextEpoch()', 'StateVersion()',
              'IsCanvasTransformDraftCurrent', 'ContainSize(', 'CoverBox('):
    assert token in canvas_scrub, token
assert 'RefreshEditSessionPreview' not in canvas_scrub and 'Checkpoint(' not in canvas_scrub
canvas_update = body('void UpdateTransformEditScrub(', 'void EndTransformEditScrub(')
fast_scrub = canvas_update.split('if (CurrentCanvasScrubProjection())', 1)[1].split('} else {', 1)[0]
assert 'InvalidateImageViewport()' in fast_scrub and 'CancelTransformInstantApply()' in fast_scrub
assert 'ArmTransformInstantApply' not in fast_scrub and 'RefreshEditSessionPreview' not in fast_scrub
assert 'PreviewEditorCanvasTransform();' in body('void EndTransformEditScrub(', 'void ResetTransformEditControl(')
assert 'Repeated FixedSize scrub samples still reuse the accepted GPU frame' in EDIT_SESSION_TESTS
