from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT.parents[1]
sys.path.insert(0, str(PROJECT / 'tools'))
from viewer_app_source import read_psd_quick_edit_source

errors = []

def read(path: Path):
    return path.read_text(encoding='utf-8', errors='replace')

def check(cond, msg):
    if not cond:
        errors.append(msg)

ui = read_psd_quick_edit_source(PROJECT)
theme = read(PROJECT / 'src' / 'editor_shell_theme.h')

check('qiewer::editorshell::BuildInspectorSplit' in ui and 'DrawHistoryPane' in ui,
      'PSD editor does not use the shared fixed inspector/history geometry')
check('g_saveOriginalButton,g_saveButton,g_imageExportButton' in ui and 'MF_POPUP' in ui,
      'PSD save/export actions are not reachable through the file submenu')
check('kBottomPanelHeight = 0' in theme and 'kToolButtonHeight' in ui and
      'g_saveOriginalButton,g_saveButton,g_imageExportButton,g_fitViewButton,g_closeButton' in ui,
      'PSD session actions are not aligned at the bottom of the shared icon rail')
check('kInspectorWidth' in ui and 'g_rightPropertiesRect' in ui and 'g_propertyScrollMaximum' in ui,
      'PSD right-panel width is not bound to shared Editor Shell metrics')
check('RDW_INVALIDATE | RDW_NOERASE' in ui,
      'Routine PSD unified-surface redraw does not preserve no-erase flicker protection')
check('qiewer::editorshell::ResolveButtonVisual(' in ui and
      'qiewer::editorshell::DrawButtonFrame(' in ui,
      'PSD buttons do not reuse the borderless normal-viewer interaction palette')
check('SetWindowSubclass' in ui and 'WM_MOUSEMOVE' in ui and 'WM_MOUSELEAVE' in ui and
      'TrackMouseEvent' in ui and 'g_hoveredOwnerDrawButton' in ui,
      'PSD owner-draw buttons do not track real hover messages')
check('qiewer::editorshell::kToolGlyphExtent' in ui,
      'PSD rail glyphs do not use the shared icon extent')
check('IDT_EDITOR_EXIT_ANIMATION' in ui and 'g_exitAnimationStartRect' in ui and
      'g_exitAnimationActive' in ui and 'BeginPsdExitAnimation' in ui and
      'PreparePsdCloseInteraction' in ui,
      'PSD close path is missing the reverse preview animation state')
check('L"PSD 编辑"' in ui and 'L"PSD 快速编辑"' not in ui,
      'PSD user-visible title still uses the old 快速编辑 wording')
check('if (tool == g_workspaceTool) return;' in ui,
      'Clicking the active PSD tool still relayouts/repaints the whole editor')
check('setVisible(g_dirtyStatus, false);' in ui,
      'PSD editor still renders the redundant detached dirty-status strip')
check('g_bottomPanelRect = RECT{};' in ui,
      'PSD still reserves the removed full-width footer')
# Full background erase is allowed for DPI-parent transitions, but ordinary layout/tool switching
# should not use it as a masking refresh strategy.
layout_start = ui.index('void Layout(HWND hwnd) {')
layout_end = ui.index('LRESULT CALLBACK WndProc', layout_start)
layout = ui[layout_start:layout_end]
check('InvalidateRect(hwnd, nullptr, TRUE)' not in layout and 'RDW_ALLCHILDREN' not in layout and
      'RedrawWindow(hwnd' not in layout and
      'for (const auto& [control, rowHeight] : propertyRows)' in layout and
      'RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME)' in layout and
      '(hnd == g_layerList || hnd == g_batchList)' in layout and
      '? RDW_INVALIDATE | RDW_ERASE | RDW_FRAME : RDW_INVALIDATE | RDW_NOERASE | RDW_FRAME' in layout and
      layout.index('RedrawWindow(hnd, nullptr, nullptr, repaintFlags)') <
      layout.index('RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME)') and
      'g_containerRemoveButton, g_moreCommandsButton, g_dirtyStatus' in layout,
      'Routine PSD Layout still erases/rebuilds the whole workspace')
check('WM_ERASEBKGND' in ui and 'return 1;' in ui[ui.index('case WM_ERASEBKGND'):ui.index('case WM_CTLCOLORSTATIC')],
      'PSD workspace does not suppress background erase flicker')

check("if (wParam == VK_ESCAPE)" in ui and "UndoPsdOperation();" in ui and "RedoPsdOperation();" in ui and
      "if (ctrl && wParam == 'S')" in ui,
      'PSD workspace Esc/Undo/Redo/Save shortcut routing is incomplete')
check('SendMessageW(g_hwnd, WM_KEYDOWN, wParam' in ui,
      'PSD image preview focus can swallow workspace-level shortcuts')

check('g_documentGeneration' in ui and
      'documentGeneration = g_documentGeneration' in ui and
      'ready->documentGeneration != g_documentGeneration' in ui and
      'ready->sessionGeneration != g_sessionGeneration' in ui and
      'LayerThumbKey(ref, revision, documentGeneration)' in ui and
      'LayerThumbRevision(' in ui and
      'if (!includeInteractionSource && ref.kind == UnifiedLayerKind::Image) return 0;' in ui and
      '(ready->revisionBound && ready->revision != g_currentRevision)' in ui,
      'PSD layer thumbnails must stay document-scoped for immutable image layers and generation-guarded across documents')

catalog_start = ui.index('std::vector<InstalledFont> EnumerateInstalledFonts()')
catalog_end = ui.index('std::optional<std::wstring> FindInstalledPostScript', catalog_start)
catalog = ui[catalog_start:catalog_end]
check('std::async(std::launch::async' in catalog and
      'return EnumerateInstalledFonts();' in catalog and
      'wait_for(std::chrono::seconds(0))' in catalog and
      'g_fonts = std::move(fonts);' in catalog and
      'IDT_PSD_FONT_CATALOG' in ui and 'StartFontCatalogLoad(hwnd);' in ui and
      'if (g_fontCatalogTask.valid()) g_fontCatalogTask.wait();' in ui,
      'PSD system-font catalog is not prepared independently and published on UI poll')
check('WM_APP_PSD_OPEN_READY' in ui and
      'PsdOpenWorkerMain' in ui and 'QueuePsdOpenJob' in ui and
      ('THREAD_MODE_BACKGROUND_BEGIN' in ui or 'THREAD_PRIORITY_LOWEST' in ui) and
      'result->document = std::make_shared<TextDocument>(job.path);' in ui and
      '.detach()' not in ui[ui.index('void OpenPsd('):ui.index('bool ValidateFontsBeforeSave', ui.index('void OpenPsd('))],
      'PSD document parsing is not routed through a bounded latest-wins worker')
check('WM_APP_PSD_PREVIEW_READY' in ui and
      'PostPsdOpenResultIfCurrent(job, std::move(openResult))' in ui and
      'const std::shared_ptr<ITextDocument> previewDocument = document->snapshot();' in ui and
      'auto base = previewDocument->mergedPreview(job.previewEdge, note);' in ui and
      ui.index('const std::shared_ptr<ITextDocument> previewDocument = document->snapshot();') <
      ui.index('PostPsdOpenResultIfCurrent(job, std::move(openResult))') <
      ui.index('auto base = previewDocument->mergedPreview(job.previewEdge, note);') and
      'g_allUnifiedLayers = std::move(result->unifiedLayers);' in ui and
      'ApplyLayerFilterPreserveSelection(false);' in ui and
      '正在解析 PSD / PSB' in ui,
      'PSD document/layer UI is not committed before merged-preview hydration on an immutable snapshot')

readiness_helpers = ui[ui.index('bool PsdCanBrowse()'):ui.index('struct PsdOpenAsyncResult')]
readiness_ui = ui[ui.index('void UpdatePsdWorkspaceReadinessUiState()'):ui.index('void SetPsdOperationStatus(const std::wstring& text) {')]
tool_switch_start = ui.index('void SetWorkspaceTool(PsdWorkspaceTool tool) {')
tool_switch = ui[tool_switch_start:ui.index('bool ScrollPropertyWheel(WPARAM', tool_switch_start)]
load_layer_ui_start = ui.index('void LoadLayerIntoUi(int idx) {')
load_layer_ui = ui[load_layer_ui_start:ui.index('void RefreshTextOverflowWarningUi()', load_layer_ui_start)]
wndproc = ui.index('LRESULT CALLBACK WndProc')
preview_handler = ui[ui.index('case WM_APP_PSD_PREVIEW_READY:', wndproc):
                    ui.index('case WM_APP_LAYER_THUMB_READY:', wndproc)]
image_start = ui.index('LRESULT CALLBACK ImagePreviewSubclassProc')
image_end = ui.index('void BeginPsdExitAnimation', image_start)
image_input = ui[image_start:image_end]
check('enum class PsdWorkspaceReadiness' in ui and
      all(state in ui for state in ['Parsing', 'ModelReady', 'PreviewPending', 'PreviewReady',
                                    'PreviewDegraded', 'Failed', 'Closing']) and
      'g_psdInitialPreviewPending' not in ui and
      'return g_doc && g_psdReadiness == PsdWorkspaceReadiness::PreviewReady &&' in readiness_helpers and
      'g_psdDocumentViewportReady && !g_previewDeviceRecovering;' in readiness_helpers and
      'case PsdWorkspaceReadiness::PreviewPending:' in readiness_helpers and
      'case PsdWorkspaceReadiness::PreviewDegraded:' in readiness_helpers,
      'PSD workspace still couples model readiness to initial preview completion')
check('const BOOL browseReady = PsdCanBrowse() ? TRUE : FALSE;' in readiness_ui and
      'const BOOL editReady = PsdCanMutate() ? TRUE : FALSE;' in readiness_ui and
      'g_layerList' in readiness_ui and 'g_layerSearchEdit' in readiness_ui and
      'g_toolSelectMoveButton' in readiness_ui and
      'if (!editReady)' in readiness_ui,
      'PSD readiness UI does not separate browse/select controls from edit controls')
check('const BOOL batchReady = (tool == PsdWorkspaceTool::Batch && PsdCanMutate()) ? TRUE : FALSE;' in tool_switch and
      'EnableWindow(control, batchReady);' in tool_switch,
      'PSD batch controls do not recover correctly when the user switches tools after preview readiness')
check('EnumerateInstalledFonts()' not in load_layer_ui and
      'PollFontCatalog()' in load_layer_ui and
      'StartFontCatalogLoad(g_hwnd)' in load_layer_ui and
      'const BOOL visualEdit = canEdit && g_fontCatalogReady && capability;' in load_layer_ui and
      'EnableWindow(g_layerNameEdit, canEdit)' in load_layer_ui,
      'PSD selection must not enumerate fonts synchronously or enable visual edits before the catalog')
check('const bool browseCommand = id == IDC_CLOSE_BUTTON' in ui and
      'id == IDC_LAYER_LIST' in ui and 'id == IDC_LAYER_SEARCH_EDIT' in ui and
      'id == IDC_TOOL_BATCH' in ui and
      'if (!PsdCanMutate() && !browseCommand && !recoveryCommand) return 0;' in ui and
      'id == IDC_UNDO && CanRecoverFailedPreview()' in ui and
      'id == IDC_TEXT_CANCEL && CanCancelFailedTextEdit()' in ui,
      'PSD command routing does not allow browse-only interaction while preview is pending')
check('if (!PsdCanBrowse() || !g_doc) return 0;' in image_input and
      'if (PsdCanMutate() && g_selectedImageLayer >= 0 &&' in image_input and
      'if (!PsdCanMutate() || !g_doc) return 0;' in image_input,
      'PSD canvas selection and transform drag are not independently gated')
check('result->revision != g_currentRevision' in preview_handler and
      preview_handler.index('result->revision != g_currentRevision') <
      preview_handler.index('g_psdReadiness = (previewReady && g_psdDocumentViewportReady)') and
      preview_handler.index('g_psdReadiness = (previewReady && g_psdDocumentViewportReady)') <
      preview_handler.index('UpdatePsdWorkspaceReadinessUiState();'),
      'PSD initial preview readiness is published before final document/revision validation')
check('job.revision = 0;' in ui and
      'g_psdReadiness = PsdWorkspaceReadiness::Failed;' in ui and
      'g_psdReadiness = PsdWorkspaceReadiness::Closing;' in ui,
      'PSD workspace readiness state lacks terminal open-failure/close transitions')

check('result->unifiedLayers = BuildUnifiedLayerRefs(*result->document);' in ui and
      ui.index('result->unifiedLayers = BuildUnifiedLayerRefs(*result->document);') <
      ui.index('PostPsdOpenResultIfCurrent(job, std::move(openResult))'),
      'PSD layer-tree traversal is still deferred to the UI thread')
check('g_hostEntryPreviewBgra.assign' in ui and
      'options.hostPreviewBgra' in ui and
      'g_hostEntryPreviewBgra.data()' in ui,
      'PSD editor does not preserve the host viewer frame while parsing/preview hydration runs')
check('g_psdOpenBusy = true;' in ui and 'g_psdOpenBusy = false;' in ui and
      'g_openBusy' not in ui,
      'PSD async-open busy state contains a stale/undeclared flag name')
base_refresh_start = ui.index('void RefreshImageBasePreview(bool includeCurrentTextEdits) {')
base_refresh = ui[base_refresh_start:ui.index('void UpdateImageTransformUi()', base_refresh_start)]
check('mergedPreview(' not in base_refresh and 'editedTextPreview(' not in base_refresh and
      'g_imageNativeBasePreview =' not in base_refresh and 'g_imageBasePreview =' not in base_refresh and
      'ScheduleExactPreviewAsync();' in base_refresh and 'RebuildImagePreviewCache();' in base_refresh,
      'PSD history refresh must preserve the original composite and use the exact worker for edited text')
preview_worker_start = ui.index('void PreviewWorkerMain()')
preview_worker_end = ui.index('bool EnsurePreviewWorkerStarted()', preview_worker_start)
preview_worker_for_snapshot = ui[preview_worker_start:preview_worker_end]
check('if (staleBeforeStart)' in preview_worker_for_snapshot and
      'if (!job.document)' in preview_worker_for_snapshot and
      'RecordPreviewDeliveryFailure(job' in preview_worker_for_snapshot and
      'if (!hydratedNativeBase)' in preview_worker_for_snapshot and
      'exactResult->nativeBase' in preview_worker_for_snapshot,
      'PSD exact worker does not reject stale work and report missing snapshots/preview failures')

check('constexpr size_t kWorkerCount = 2;' in ui and
      'g_layerThumbQueue' in ui and 'g_layerThumbQueue.push_front' in ui and
      '.detach()' not in ui[ui.index('void RequestLayerThumbAsync'):ui.index('std::shared_ptr<LayerThumbBitmap> CachedLayerThumb')],
      'PSD layer thumbnails still launch unbounded detached decode threads')
check('void StopPreviewWorker()' in ui and
      'g_previewPendingJob.reset();' in ui[ui.rindex('void StopPreviewWorker()'):ui.index('void ShutdownPreviewWorker()', ui.rindex('void StopPreviewWorker()'))] and
      '.join()' not in ui[ui.rindex('void StopPreviewWorker()'):ui.index('void ShutdownPreviewWorker()', ui.rindex('void StopPreviewWorker()'))],
      'PSD workspace close can still join a heavy exact-preview worker on the UI thread')
preview_worker = ui[ui.index('void PreviewWorkerMain()'):ui.index('bool EnsurePreviewWorkerStarted()', ui.index('void PreviewWorkerMain()'))]
check('std::lock_guard<std::mutex> postLock(g_previewWorkerMutex);' in preview_worker and
      'g_previewGeneration.load(std::memory_order_relaxed) == job.generation' in preview_worker and
      'const bool posted = PostPreviewAsyncResult(job.notifyWindow, std::move(exactResult));' in preview_worker and
      'StorePreviewDeliveryFailureLocked(' in preview_worker and 'job, L"PSD' in preview_worker,
      'PSD exact-preview final stale check, failed-post receipt and PostMessage are not linearized with StopPreviewWorker')
check('PostPsdOpenResultIfCurrent' in ui and
      'PostPsdInitialPreviewIfCurrent' in ui and
      'std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);' in ui[ui.index('PsdAsyncPostStatus PostPsdOpenResultIfCurrent'):ui.index('void NotifyHostPsdReady')],
      'PSD open/initial-preview producers can post after open-generation invalidation')
layer_worker = ui[ui.index('void LayerThumbWorkerMain()'):ui.index('void EnsureLayerThumbWorkers()', ui.index('void LayerThumbWorkerMain()'))]
check('std::lock_guard<std::mutex> postLock(g_layerThumbQueueMutex);' in layer_worker and
      '!g_layerThumbWorkersStop && !stale() && IsWindow(job.notify)' in layer_worker and
      'PostMessageW(job.notify, WM_APP_LAYER_THUMB_READY' in layer_worker,
      'PSD layer-thumbnail producer can post after epoch cancellation/close drain')
check('SetControlledPreviewPostPause' in ui and
      'ControlledPreviewPostPaused' in ui and
      'ConsumeControlledPreviewPostAccepted' in ui and
      'producer did not reach its pre-post pause' in read(ROOT / 'tests' / 'core_selftest.cpp'),
      'PSD close regression does not exercise a producer paused immediately before final PostMessage')
check('void ShutdownNativeExecution() noexcept' in ui and
      'ShutdownLayerThumbWorkers();' in ui and
      'ShutdownPreviewWorker();' in ui and
      'ShutdownPsdOpenWorker();' in ui and
      'qiewer::psdedit::ShutdownNativeExecution();' in ui and
      'qiewer::psdedit::ShutdownNativeExecution();' in read(ROOT / 'tests' / 'core_selftest.cpp'),
      'PSD native workers do not share the public final join API with the static finalizer')
check('deferShowUntilReady' in ui and 'NotifyHostPsdReady(true);' in ui and
      'kMessageQuickEditReady' in read(ROOT / 'src' / 'psd_quick_edit.h'),
      'PSD editor cannot defer reveal until its first stable preview is ready')
core = read(ROOT / 'src' / 'psd_text_core.cpp')
check('bounded direct sampling' in core and 'bounded RLE row sampling' in core,
      'bounded PSD initial preview still hydrates complete RGB planes before downsampling')

# Ordinary PSD export/save success is status/toast feedback. Safety prompts and
# failure dialogs remain separate, so a future UI cleanup cannot reintroduce a
# blocking success acknowledgement after publication.
check('SetPsdOperationStatus(L"渲染导出完成：" + exportPath.wstring());' in ui and
      'L"渲染导出完成。\\n\\n已包含当前可安全栅格化的文字修改和图像替换。' not in ui,
      'PSD export success still opens the old blocking information dialog')
check('NotifyQuickEditSaved(false);' in ui and
      'PsdSaveMessageBox(g_hwnd, L"PSD 副本已保存。原文件未修改。"' not in ui,
      'PSD save-copy success still opens a second blocking information dialog')
check('ResolveInspectorSyncStatus' in ui and 'g_inspectorStatusRect' in ui and
      'SetPsdDynamicLabelText(g_infoLabel,' in ui,
      'PSD operation status is not wired to the fixed inspector status surface')

# The controlled GUI sequence must enter the same production render-export and
# Save Copy callers as the user-facing buttons. Its file destinations are
# project-local test inputs; they only replace the native picker result and do
# not bypass staging, publication, or image reopen checks.
check('ReadControlledRenderExportTarget' in ui and
      'QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH' in ui and
      'PSD_CONTROLLED_RENDER_EXPORT' in ui and
      'sendRenderExport()' in ui,
      'PSD controlled sequence does not exercise and reopen the native render-export path')
check('PSD_CONTROLLED_SAVE_COPY' in ui and
      'NotifyQuickEditSaved(false);' in ui,
      'PSD controlled sequence has no positive Save Copy publication evidence')
check('QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL' in ui and
      'PSD_CONTROLLED_SAVE_CANCEL' in ui and
      'sendSaveAsCancel()' in ui,
      'PSD controlled sequence does not assert Save Copy cancellation preserves the edit')
store_image_start = ui.index('void StoreCurrentImageEdits() {')
store_image = ui[store_image_start:ui.index('std::wstring BuildImageStatus(', store_image_start)]
check('ImageContentTransformChanged(ii)' in store_image and
      'transform_dirty_preserved=' in ui,
      'PSD UI synchronization must preserve a scale/offset/rotation-only edit for save and export')
check('RunControlledExportFeedback(HWND workspace)' in read(ROOT / 'src' / 'psd_quick_edit.h') and
      'transform_dirty_preserved=' in ui and
      'controlled_export_feedback_complete' in ui and
      'source_identity_preserved' in ui,
      'PSD controlled export feedback seam does not cover transformed non-text PSD copies')

# Async failures are retained by the existing PSD owner and consumed on its UI timer.
check('PsdAsyncPostStatus::DeliveryFailed' in ui and
      'StorePsdOpenDeliveryFailureLocked' in ui and
      'RecordPsdOpenDeliveryFailure' in ui and
      'HandlePsdAsyncDeliveryRecovery()' in ui and
      'if (wParam == IDT_PSD_ASYNC_RECOVERY)' in ui and
      'g_previewAsyncPending' in ui,
      'PSD async open/preview post failures do not have a currentness-checked UI recovery path')
check('g_readyNotificationPending' in ui and
      'SendMessageTimeoutW(g_parentHwnd' in ui and
      'NotifyHostPsdReady(g_readyNotificationSuccess, false)' in ui,
      'PSD host-ready post failure has no nonblocking retry path')

# Phase 1 image transactions share one baseline/commit boundary. A no-op
# must restore the baseline and leave both Revision and Dirty unchanged.
commit_start = ui.index('bool CommitOperationFromBaseline(std::shared_ptr<ITextDocument> baseline, const wchar_t* label) {')
commit_end = ui.index('void ConfirmPendingTextEdit();', commit_start)
commit = ui[commit_start:commit_end]
check('PsdDocumentEditableStateEqual(*baseline, *g_doc)' in commit and
      commit.index('return false;') < commit.index('g_undoHistory.push_back') and
      'g_currentRevision = ++g_revisionSequence;' in commit and
      'return true;' in commit and
      'CancelExactPreviewWork();' in ui[ui.index('void ScheduleExactPreviewAsync() {'):ui.index('void StopPreviewWorker() {')] and
      'ScheduleExactPreviewAsync();' in commit,
      'PSD operation commit does not suppress no-op history/Dirty changes or retire transient preview work')
check('bool BeginPsdImageInteractionTransaction(' in ui and
      'CapturePsdInteractionCoverage' in ui and 'CheckPsdInteractionCoverage' in ui and
      'g_imageInteractionLayer == g_selectedImageLayer' in ui and
      'g_imageInteractionLayer = -1;' in ui and
      'changed = CommitOperationFromBaseline' in ui,
      'PSD image inputs do not share a selection-bound transaction baseline')
image_input_start = ui.index('LRESULT CALLBACK ImagePreviewSubclassProc')
image_input_end = ui.index('bool ConfirmPsdOutputTarget', image_input_start)
image_input = ui[image_input_start:image_input_end]
capture_loss = image_input[image_input.index('case WM_CAPTURECHANGED:'):image_input.index('case WM_MOUSEMOVE:')]
check('case WM_CAPTURECHANGED:' in image_input and
      'CancelPsdImageInteraction();' in capture_loss and
      'FinishPsdImageInteraction();' not in capture_loss and
      'case WM_CANCELMODE:' in image_input and
      'CancelPsdImageInteraction();' in image_input,
      'PSD image interaction must cancel capture loss and roll back cancel mode')
check('if (g_previewDragging || g_imageInteractionBaseline)' in ui and
      'CancelPsdImageInteraction();' in ui,
      'Esc does not cancel an active PSD image transaction before closing the workspace')
select_start = ui.index('void SelectUnifiedLayerByRef(const UnifiedLayerRef& requested) {')
select_end = ui.index('std::optional<UnifiedLayerRef> HitTestWorkspaceLayer', select_start)
check('FinishPsdImageInteraction();' in ui[select_start:select_end],
      'PSD layer selection can leave an image transaction open')
tool_start = ui.index('void SetWorkspaceTool(PsdWorkspaceTool tool) {')
tool_end = ui.index('bool ScrollPropertyWheel', tool_start)
check('FinishPsdImageInteraction();' in ui[tool_start:tool_end],
      'PSD tool switching can leave an image transaction open')
check('IDT_IMAGE_PREVIEW_SETTLE_BASE' in ui and
      'g_imagePreviewSettleTimerId && wParam == g_imagePreviewSettleTimerId' in ui and
      'if (!SetTimer(g_hwnd, timerId' in ui,
      'PSD settle timer can let a queued old WM_TIMER commit a newer gesture or leave it open on timer creation failure')
scale_input = ui[ui.index('LRESULT CALLBACK ImageScaleTrackSubclassProc'):ui.index('bool ConfirmPsdOutputTarget')]
scale_capture = scale_input[scale_input.index('case WM_CAPTURECHANGED:'):scale_input.index('case WM_CANCELMODE:')]
check('ImageScaleTrackSubclassProc' in ui and
      'SetWindowSubclass(g_imageScaleTrack, ImageScaleTrackSubclassProc, 1, 0)' in ui and
      'CancelPsdImageInteraction();' in scale_capture and
      'FinishPsdImageInteraction();' not in scale_capture and
      'case WM_CANCELMODE:' in scale_input and
      'scrollCode == TB_THUMBTRACK || scrollCode == TB_THUMBPOSITION' in ui,
      'PSD scale slider does not keep thumb tracking in one capture-aware transaction')
for operation_name in ('UndoPsdOperation', 'RedoPsdOperation', 'SaveDocument', 'SaveOriginalDocument', 'ExportImageModulePreview'):
    operation_start = ui.index('void ' + operation_name + '()')
    operation_end = ui.find('\n}', operation_start)
    check('FinishPsdImageInteraction();' in ui[operation_start:operation_end],
          'PSD ' + operation_name + ' can run before the active image transaction is committed')
core_selftest = read(ROOT / 'tests' / 'core_selftest.cpp')
check('runPsdQuickEditImageTransactionRegression' in core_selftest and
      'no-op image click created a dirty history node' in core_selftest and
      'Esc did not cancel the active image transaction' in core_selftest and
      'capture loss did not cancel the active image transaction' in core_selftest and
      'Select/Move arrow key did not create an edit transaction' in core_selftest and
      'scale thumb tracking committed before the gesture ended' in core_selftest and
      'scale capture loss committed an interrupted draft' in core_selftest and
      'scale release did not commit the completed gesture' in core_selftest and
      'scale WM_CANCELMODE did not restore its baseline' in core_selftest and
      'grouped Select/Move arrow-key edit' in core_selftest and
      'canvas wheel did not zoom the canvas' not in core_selftest and
      'canvas wheel created a layer edit or history entry' in core_selftest and
      'never edits layer geometry, history, dirty or revision' in ui,
      'PSD GUI regression does not cover no-op/cancel/capture/keyboard/wheel/slider transaction paths')

# Exact-preview failure recovery must be independent of the edited layer kind.
check('bool CanRecoverFailedPreview()' in ui and
      'if (CanCancelFailedTextEdit())' in ui and
      'RestoreReadinessForPreviewRecovery();' in ui and
      'injectCurrentPreviewFailure();' in ui,
      'PSD failed draft/committed edit cannot be recovered through existing history')
check(image_input.count('if (GetCapture() != hwnd)') >= 3 and
      'Both image and text transactions must include its position.' in image_input,
      'PSD mouse release loses final displacement or leaves a gesture without capture')

# Phase 2: all visual edit classes share one immutable preview operation descriptor.
check('enum class PreviewOperationKind' in ui and
      'struct PreviewOperation' in ui and
      'PreviewOperation DescribePreviewOperation(const ITextDocument& doc)' in ui and
      'operation.hasImageReplacement' in ui and
      'operation.hasImageContentTransform' in ui and
      'operation.hasImageContainerTransform' in ui and
      'operation.hasTextEdit' in ui,
      'PSD preview operations do not classify text, replacement, content and container edits')
check('job.operation = operation;' in ui and
      'if (job.operation.hasTextEdit)' in ui and
      'if (job.operation.hasImageEdits())' in ui and
      'result->operationKind != DescribePreviewOperation(*g_doc).kind' in ui,
      'PSD exact preview worker does not carry and validate the operation identity')
check('DocumentHasPendingImagePreviewEdit' in ui and
      'ImageContentTransformChanged(image)' in ui and
      'ImageContainerChanged(image)' in ui and
      'HasPendingImagePreviewEdit()' in ui,
      'PSD preview scheduling still ignores source-less image transforms')
check('CollectImagePreviewNativeRois' in ui and
      'oldLeft = ii.originalContainer.x' in ui and
      'newRight = static_cast<double>(target.right)' in ui and
      'const bool oldInside' in ui and 'const bool newInside' in ui,
      'PSD transform preview does not restore/sample the union of original and current image bounds')
check('useInteractionSourcePreview' in ui and
      'ii.interactionSourcePreview' in ui and
      'RequestLayerThumbAsync(sourceRef, true)' in ui and
      'worker-prepared original-layer preview did not enable image transforms' in core_selftest,
      'PSD original-layer live preview does not use a bounded worker-prepared source')
check('supportsMergedDeltaTransform' not in ui and 'supportsMergedDeltaReplacement' not in ui and
      'isLayerInsideGroup' not in ui and
      'Layer is fully locked.' in core and 'Layer position is locked.' in core and 'Layer content is locked.' in core and
      'LayerOperation::TransformContent' in ui,
      'PSD transform capability must not lock layers solely for group/mask/effect structure')
check('PreviewHashDouble(ii.imageRotation)' in ui and
      'PreviewHashDouble(ii.currentContainer.rotation)' in ui and
      'PreviewHashDouble(target.originalContainer.width)' in ui,
      'PSD compositor caches do not include image/container transform geometry')
# S4 retired the S0 CPU fast-interaction backdrop in favor of S3 ViewportCompositor.
check('BuildFastInteractionBackdrop' not in ui and
      'g_imageFastBackdropPreview' not in ui and
      'g_previewFastInteraction' not in ui and
      'FastImageOverlayOccludedByUpperLayer' not in ui,
      'Legacy S0 BuildFastInteractionBackdrop path must be completely removed in S4')
check('HitTestViewportScene(' in ui[ui.index('std::optional<UnifiedLayerRef> HitTestWorkspaceLayer'):ui.index('void PopulateLayerList(')],
      'HitTestWorkspaceLayer must consume S3 ViewportScene real Alpha hit-testing')
check('TransformViewportLayers(' in ui and 'UpdateViewportDragPreview' in ui,
      'PSD live interaction preview must use S3 TransformViewportLayers')
check('GroupScaleCapability' in ui and 'ScaleGroupDescendantsFromBaseline' in ui,
      'PSD group scale capability and baseline scaling must be wired')
check('目标图层位于组内，或当前 PSD 可见合成结构含不支持的蒙版、效果、剪贴或混合模式' not in ui and
      '目标图层位于组内，或 PSD 可见合成结构含不支持的蒙版、效果、剪贴或混合模式' not in ui and
      'imageSourceReplacementCapability(size_t i) const override' in ui and
      'imageContainerTransformCapability(size_t i) const override' in ui,
      'PSD image capabilities must stay editable inside groups/clipping/effects')
check('struct LinkedLayerTargets' in ui and 'CollectAttachedChildrenForBase' in ui and
      'TranslateAttachedChildren' in ui and 'RelinkAttachedChildrenAfterContainerChange' in ui,
      'PSD parent-child/clipping attachments are not linked to base-layer edits')
check('requireImageCapability(imageSourceReplacementCapability(i), "image replacement")' in ui and
      'requireImageCapability(imageContentTransformCapability(i), "image content transform")' in ui and
      'requireImageCapability(imageContainerTransformCapability(i), "image container transform")' in ui,
      'PSD save can serialize an image operation that the preview capability gate rejected')
check('if (useInteractionSourcePreview) {' in ui and
      'else if (ii.originalRaster)' in ui and
      'currentImage[index] = *ii.originalRaster;' in ui and
      'if (!effectiveSource && useInteractionSourcePreview)' in ui and
      'if (useInteractionSourcePreview) return nullptr;' in ui,
      'PSD interactive compositor must stay on bounded worker-prepared sources without UI-thread full decodes')
check('contentTransformReason' in ui and 'containerTransformReason' in ui and
      '内容变换只读：' in ui and '容器变换只读：' in ui,
      'PSD Inspector does not explain why unsupported transform controls are disabled')
equality_start = ui.index('bool PsdDocumentEditableStateEqual(const ITextDocument& a, const ITextDocument& b) {')
equality_end = ui.index('bool CommitOperationFromBaseline', equality_start)
check('interactionSourcePreview' not in ui[equality_start:equality_end],
      'PSD interaction-source presentation cache incorrectly participates in Dirty/Undo equality')
snapshot_start = ui.index('std::shared_ptr<ITextDocument> snapshot() const override {')
snapshot_end = ui.index('bool hasVisualTextEdit() const override', snapshot_start)
check('image.interactionSourcePreview.reset();' in ui[snapshot_start:snapshot_end],
      'PSD interaction-source presentation cache is retained by history/worker snapshots')
check('ready->revision != g_currentRevision' in ui and
      'result->revision != g_currentRevision' in ui and
      'result->operationKind != DescribePreviewOperation(*g_doc).kind' in ui,
      'PSD preview and interaction-source deliveries do not validate revision/operation currentness')
check('kMaxOverlappingSourcePrefetch = 8' in ui and
      'image.interactionSourcePreview.reset();' in ui and
      'cachedOverlappingSources >= 8' in ui,
      'PSD interactive source proxy cache is not bounded to the selected overlap region')
check('RequestImageInteractionSourcesForRegion(static_cast<size_t>(idx));' in ui and
      'ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked' in ui,
      'PSD linked-move must keep interaction source prefetching and clipping-move mode gating')
check('UpdateViewportDragPreview();' in ui[ui.index('void RebuildImagePreviewCache() {'):ui.index('void UpdateImagePreviewHint() {')] or
      'g_originalViewportScene' in ui[ui.index('void RebuildImagePreviewCache() {'):ui.index('void UpdateImagePreviewHint() {')],
      'PSD rebuild must restore or keep the S3 viewport scene instead of a stale fast backdrop')
drag_frame_start = ui.index('void ApplyPendingImageDragFrame(HWND hwnd) {')
drag_frame_end = ui.index('void FinishPsdImageInteraction() {', drag_frame_start)
scale_frame_start = ui.index('void ApplyPendingImageScaleFrame(bool deferExactPreview = false) {')
scale_frame_end = ui.index('void RebuildImagePreviewCache() {', scale_frame_start)
check('RebuildImagePreviewCache' not in ui[drag_frame_start:drag_frame_end] and
      'deferExactPreview' in ui[scale_frame_start:scale_frame_end] and
      'ApplyPendingImageScaleFrame(true);' in ui,
      'PSD unsafe drag/slider gestures enqueue exact preview work every frame instead of once on release')
check('TranslateAttachedChildren' in ui and 'RelinkAttachedChildrenAfterContainerChange' in ui and
      'CollectAttachedChildrenForBase' in ui and 'FindClippingBaseName' in ui and
      '其他图层已有容器变换' not in ui and '其他图层已有图片修改' not in ui,
      'PSD edits must link parent/child/clipping layers instead of blocking cross-layer operations')


# Phase 6: fail closed and retain the last accepted raster on preview failure.
rebuild = ui[ui.index('void RebuildImagePreviewCache() {'):ui.index('void UpdateImagePreviewHint() {')]
check(rebuild.index('if (g_imageInteractionBaseline)') < rebuild.index('CancelExactPreviewWork();') and
      'CompositeImageEditsInto(' not in rebuild and 'QueueExactPreviewAsync();' in rebuild,
      'PSD draft or committed edits can publish an unaccepted UI-thread composite')
check('bool CompositeImageEditsInto(' in ui and 'return composed;' in ui and
      'return !cancelled();' in ui and
      ui.count('if (!CompositeImageEditsInto(*full))') == 2,
      'PSD compositor must publish pixels instead of failing closed on approximate real-world structures')
close_request = ui[ui.index('void PreparePsdCloseInteraction(HWND hwnd) {'):ui.index('void DiscardPsdAsyncMessage(')]
drop_start = ui.index('case WM_DROPFILES: {')
drop_case = ui[drop_start:ui.index('case WM_MOUSEWHEEL: {', drop_start)]
check('FinishPsdImageInteraction();' in close_request and
      'IDT_PSD_ASYNC_RECOVERY' not in close_request and 'IDT_PSD_FONT_CATALOG' not in close_request and
      'CancelExactPreviewWork' not in close_request and
      'if (answer != IDOK) return false;' in close_request and
      'if (!ConfirmDiscardOrSaveCurrentPsd(hwnd, false)) return 0;' in ui and
      'if (!ConfirmDiscardOrSaveCurrentPsd(hwnd, true)) return 0;' in drop_case and
      drop_case.index('ConfirmDiscardOrSaveCurrentPsd(hwnd, true)') < drop_case.index('OpenPsd(droppedPath);') and
      'MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2' in close_request,
      'PSD canceled close retires live work or degraded dirty workspace cannot exit safely')
check('SetTimer(g_hwnd, IDT_IMAGE_SCALE_FRAME, IMAGE_SCALE_FRAME_MS, nullptr) != 0' in ui,
      'PSD scale frame timer failure is not observed')
drag_input = ui[ui.index('LRESULT CALLBACK ImagePreviewSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {'):]
pointer_move = drag_input[drag_input.index('case WM_MOUSEMOVE:'):drag_input.index('case WM_TIMER:')]
check('g_previewDragLatest = POINT' in pointer_move and
      'if (!g_previewDragFramePending) InvalidateRect(hwnd, &g_canvasRect, FALSE);' in pointer_move and
      'if (g_previewDragFramePending) ApplyPendingImageDragFrame(hwnd);' in drag_input and
      drag_input.index('ApplyPendingImageDragFrame(hwnd);') < drag_input.index('PaintImagePreviewCanvas(hwnd);') and
      'ApplyPendingImageDragFrame(g_imagePreview);' in ui[drag_frame_end:],
      'PSD drag must coalesce the latest point into the next paint and consume the final point on release')

# Visual Save/Save Copy must use the native composite, not the legacy metadata path.
core = read(ROOT / 'src' / 'psd_text_core.cpp')
save_impl = ui[ui.index('psdtext::SaveReport saveAs(const std::wstring& path) const override'):ui.index('std::shared_ptr<ITextDocument> snapshot() const override')]
check('working.editedTextCompositePreview(0, note, &fidelity)' in save_impl and
      'if (!refreshedComposite || fidelity == psdtext::TextCompositeFidelity::Provisional)' in save_impl and
      save_impl.index('fidelity == psdtext::TextCompositeFidelity::Provisional') <
      save_impl.index('working.validateTextCompositeForSave(*refreshedComposite, textNote)') and
      'ComposeImageEditsForSave(*this, *refreshedComposite, imageNote)' in save_impl and
      'refreshedComposite ? &*refreshedComposite : nullptr' in save_impl and
      'if (!supportsCompositeRefresh())' in save_impl,
      'PSD visual save can bypass native composite preparation')
strict_save = core[core.index('SaveReport Document::saveAs('):]
check(strict_save.index('encodeRefreshedComposite(*refreshedComposite)') < strict_save.index('out = staging->buildFile()') and
      strict_save.index('report.thumbnail_refreshed = replaceEmbeddedThumbnail') < strict_save.index('report.stagedIdentity = writeAll') and
      'if (!report.thumbnail_refreshed) fail(' in strict_save and
      'report.merged_composite_refreshed = true;' in strict_save,
      'PSD visual save can publish stale merged pixels or thumbnail on refresh failure')
check(strict_save.index('staging.emplace(*this)') < strict_save.index('out = staging->buildFile()') and
      strict_save.index('auto committed = parseSerialized(out)') < strict_save.index('report.stagedIdentity = writeAll') <
      strict_save.index('*this = std::move(committed)') and
      'retryPreview->rgb==moved->rgb' in core_selftest and 'secondMerged->rgb==second->rgb' in core_selftest,
      'PSD failed serialization can mutate the live core or leave a stale retry baseline')
check('verifiedTextTranslationSource(index, note)' in core and 'prepareTextTranslationProxy' in core and
      'ready->textMoveProxyOnly' in ui and 'g_textMoveProxyLive =' in ui and
      'DrawPreviewBitmapD2D(g_textMoveGlyphBitmap.Get()' in ui and
      'worker-verified text move proxy did not become ready' in core_selftest,
      'PSD text move lacks worker-proved pixel proxy or controlled regression')

check('LoadLayerViewPreferences();' in ui and 'SaveLayerViewPreferences();' in ui and
      'g_openIdentity.hasChangeTime' in ui and 'DecodeLayerViewPreferences(bytes, identity, g_doc->rawLayerCount())' in ui and
      'PublishLayerViewPreferences(path, *encoded)' in ui and 'testLayerViewPreferences();' in core_selftest,
      'PSD layer presentation preferences lack exact-version persistence or regression coverage')

check(ui.find('row(g_fontStatus,') < ui.find('pairControlsRow(g_textCancelButton, g_textConfirmButton') and
      'pairControlsRow(g_textCancelButton, g_textConfirmButton' in ui,
      'PSD text Confirm/Cancel actions must remain the final Inspector rows')
text_case_start = layout.index('switch (inspectorState)')
text_case = layout[layout.index('case PsdInspectorState::TextLayer:', text_case_start):]
check('addSectionRow(g_textEdit, textEditH);' in text_case and
      'std::clamp(wrappedLines, 2, 5)' in text_case and
      'beginSectionCard(L"位置与尺寸"' in text_case and
      'addSectionInlineParamRow(L"旋转"' in text_case,
      'PSD text inspector must use SectionCard split, auto-sizing text box (2-5 lines), and unified geometry')

check('testPreviewOcclusionGeometry();' in core_selftest and
      'ResolveActiveViewportScene()' in ui,
      'PSD preview occlusion geometry test must remain intact while S4 uses S3 ViewportCompositor')

workspace_wndproc_start = ui.index('LRESULT CALLBACK WndProc(')
workspace_wheel_start = ui.index('case WM_MOUSEWHEEL:', workspace_wndproc_start)
workspace_wheel_end = ui.index('case WM_VSCROLL', workspace_wheel_start)
workspace_wheel = ui[workspace_wheel_start:workspace_wheel_end]
check('if (ScrollPropertyWheel(wParam, lParam)) return 0;' in workspace_wheel and
      'g_imagePreview && IsWindow(g_imagePreview)' in workspace_wheel and
      'SendMessageW(g_imagePreview, WM_MOUSEWHEEL, wParam, lParam)' in workspace_wheel,
      'PSD workspace wheel input does not reach the preview-owned canvas zoom handler')
preview_wheel_start = image_input.index('case WM_MOUSEWHEEL:', image_input.index('case WM_LBUTTONUP:'))
preview_wheel_end = image_input.index('case WM_LBUTTONDBLCLK:', preview_wheel_start)
preview_wheel = image_input[preview_wheel_start:preview_wheel_end]
zoom_start = ui.index('bool ZoomPsdCanvasByWheel(')
zoom_helper = ui[zoom_start:ui.index('\n}\n', zoom_start) + 3]
check('ZoomPsdCanvasByWheel(hwnd, wParam, lParam);' in preview_wheel and
      'BeginFastImageInteraction' not in preview_wheel and
      'userScale' not in preview_wheel and 'removedScale' not in preview_wheel and
      'g_canvasZoom' in zoom_helper and 'g_doc' not in zoom_helper and
      'ScrollPropertyWheel(wParam, lParam)' in preview_wheel,
      'PSD canvas wheel must change presentation zoom only and never edit layer geometry')
check('LayerOperation::TextGeometryScale' in ui[ui.index('PsdTextGeometryScaleEnabled'):ui.index('LayerCapability TextVisualEditCapability')] and
      'use_affine_matrix' in ui and 'setTextTransform' in core and
      'patchDouble(tyshWorking, 2, nxx)' in core and 'HasTextGeometryTransform' in ui and
      'canScaleText' in ui and 'EM_SETREADONLY, canScaleText ? FALSE : TRUE' in ui,
      'PSD text vector geometry scale, rotation and native TySh affine matrix writeback contract is missing')
check('PsdClippingMoveMode::Independent' in ui and 'PsdClippingMoveMode::Linked' in ui and
      'IDC_CLIPPING_MOVE_INDEPENDENT' in ui and 'IDC_CLIPPING_MOVE_LINKED' in ui and
      'IDC_CLIPPING_MOVE_CANCEL' in ui and 'AttachedChildrenCanTransform' in ui and
      'TranslateAttachedChildrenFromBaseline' in ui and
      'ResolveActiveViewportScene()' in ui[ui.index('bool PrepareViewportDragPreviewBase(bool scaling) {'):ui.index('void UpdateViewportDragPreview() {')],
      'PSD clipping move policy, shared transaction and S3 viewport drag base contract is missing')
check('working.validateTextCompositeForSave(*refreshedComposite, textNote);' in ui and
      'prevalidatedTextComposite = *refreshedComposite;' in ui and
      'prevalidatedTextComposite ? &*prevalidatedTextComposite : nullptr' in ui and
      'struct PsdOperationCapabilities' in ui and 'bool canPreview = false;' in ui and
      'bool canCommitEdit = false;' in ui and 'bool canSavePSD = false;' in ui and
      'bool canExportFlattened = false;' in ui,
      'PSD mixed-save text proof or operation capability handoff structure is missing')
check('NumericScrubCallbacks' in ui and 'AttachNumericScrubEdit' in ui and
      'BeginPsdNumericFieldScrub' in ui and 'FinishPsdNumericFieldScrub' in ui,
      'PSD numeric properties do not reuse the shared numeric scrub transaction lifecycle')

text_capability = core[core.index('if (operation == LayerOperation::EditText)'):
                       core.index('if (operation == LayerOperation::MoveContainer && info.text_index)')]
check('LayerOperation::EditText' in ui[ui.index('LayerCapability TextVisualEditCapability'):
                                      ui.index('class TextDocument final')] and
      all(flag not in text_capability for flag in ('multiple_style_runs', 'multiple_paragraph_runs',
                                                   'has_layer_effects', 'has_pixel_mask')) and
      'advanced_text_style' in text_capability,
      'PSD text capability must allow multi-run/effect layers while only gating true geometry limits')
rasterize_helper = ui[ui.index('psdtext::RasterizedText RasterizePsdTextLayer'):
                      ui.index('auto resolveFont', ui.index('psdtext::RasterizedText RasterizePsdTextLayer'))]
check('multiple_style_runs' not in rasterize_helper and
      'multiple_paragraph_runs' not in rasterize_helper,
      'PSD text rasterizer still refuses multi-run/multi-paragraph text edits')
check('PsdTextToEditControl' in ui and 'EditControlToPsdText' in ui and
      ui.count('EditControlToPsdText(GetWindowTextString(g_textEdit))') == 2 and
      'PsdTextToEditControl(li.editedText)' in ui,
      'PSD text edit control does not convert PSD CR line breaks to/from Win32 edit lines')
check('/TextObjects' in core and 'namedTxt2TextModel' in core and
      'mutateNamedTxt2Font' in core and 'namedTxt2StyleFeatures' in core and
      'namedTxt2FontNameValue' in core,
      'PSD legacy named Txt2 text/font runs are not synchronized on save')
check('Preserve the rendered interior appearance' in core and
      'renderedTranslatedGlyphs' in core and
      'inpaintGlyphRegionOnRgb' in core,
      'PSD text translation does not preserve rendered effects/clipped appearance pixels')
check(all(x in ui for x in ('g_imageOffsetXLabel', 'g_imageOffsetYLabel', 'g_imageRotationLabel',
                             'g_containerXLabel', 'g_containerYLabel', 'g_containerWLabel',
                             'g_containerHLabel', 'g_containerRotationLabel', 'g_layerAliasLabel',
                             'L"X 偏移"', 'L"Y 偏移"', 'L"旋转 (°)"')) and
      'pairLabeledRow' in ui and 'measureLabelH' in ui,
      'PSD inspector transform inputs do not expose aligned labels or measured label heights')
# S5-1 full-resolution writeback, capability matrix, refusal redlines and cleanup contracts.
core_h = read(ROOT / 'src' / 'psd_text_core.h')
comp_h = read(ROOT / 'src' / 'psd_viewport_compositor.h')
check('RenderViewportSceneFullResolution' in comp_h and 'RenderViewportSceneFullResolution' in ui,
      'S5-1 full-resolution unified compositor renderer is missing from header or save/export path')
check('setLayerPixelMaskBounds' in core_h and 'setLayerPixelMaskBounds' in core and
      'working.setLayerPixelMaskBounds(' in ui,
      'S5-1 pixel mask bounds synchronization is missing')
check('textSaveCapability' in core_h and 'textSaveCapability' in core and
      'ValidateWritebackCapabilitiesBeforeSave' in ui and
      'if (!g_doc || !ValidateFontsBeforeSave() || !ValidateWritebackCapabilitiesBeforeSave()) return;' in ui and
      'if (!g_doc || g_openPath.empty() || !ValidateFontsBeforeSave() || !ValidateWritebackCapabilitiesBeforeSave()) return;' in ui,
      'S5-1 save-time writeback capability matrix / missing-font refusal gate is incomplete')
check('Saved PSD merged composite pixel verification failed.' in core and
      'Saved PSD structure verification failed before commit.' in core,
      'S5-1 post-parse structure and merged-pixel verification before writeAll is missing')
check('published.recoveryPath.empty() && !published.publicationUnknown' in ui,
      'S5-1 unconsumed stage cleanup on non-uncertain publish failure is missing')

# T1: single SelectMove editing tool + Batch view toggle + session-only imageContentAdjustMode.
tool_enum_start = ui.index('enum class PsdWorkspaceTool')
tool_enum = ui[tool_enum_start:ui.index('};', tool_enum_start) + 2]
check('SelectMove = 0' in tool_enum and 'Batch = 1' in tool_enum and
      all(x not in tool_enum for x in ('Text', 'ImageReplace', 'Transform')),
      'T1 PsdWorkspaceTool must contain only SelectMove and Batch')
check(all(x not in ui for x in ('IDC_TOOL_TEXT', 'IDC_TOOL_IMAGE', 'IDC_TOOL_TRANSFORM',
                                'g_toolTextButton', 'g_toolImageButton', 'g_toolTransformButton')),
      'T1 removed legacy left-rail tool IDs or HWNDs still exist')
dblclk_block = image_input[image_input.index('case WM_LBUTTONDBLCLK:'):image_input.index('case WM_KEYDOWN:')]
wnd_keydown = ui[ui.index('case WM_KEYDOWN:', wndproc):ui.index('case WM_CLOSE:', wndproc)]
check('bool g_imageContentAdjustMode = false;' in ui and
      'SetImageContentAdjustMode(true);' in dblclk_block and
      'SetImageContentAdjustMode(false);' in dblclk_block and
      'SetImageContentAdjustMode(!g_imageContentAdjustMode);' in ui and
      'if (wParam == VK_RETURN && PsdImageContentAdjustActive())' in wnd_keydown and
      'if (PsdImageContentAdjustActive())' in wnd_keydown[wnd_keydown.index('if (wParam == VK_ESCAPE)'):],
      'T1 g_imageContentAdjustMode entry/exit wiring is incomplete')
# T2: full UI v2.1 control unification (zero Win32 legacy styles / dialogs).
check('WS_EX_CLIENTEDGE' not in ui and 'ChooseColorW' not in ui and 'TBS_AUTOTICKS' not in ui,
      'T2 legacy Win32 control styles or dialogs (WS_EX_CLIENTEDGE/ChooseColorW/TBS_AUTOTICKS) remain')
check(all(sym in ui for sym in (
          'EnableCenteredEditRoundedBorder(', 'ShowHslColorPicker(',
          'DrawPropertyTrackbar(', 'TrackOwnerDrawCombo(', 'TBS_NOTICKS')) and
      ui.count('CBS_OWNERDRAWFIXED') >= 5 and
      ui.count('CBS_OWNERDRAWFIXED') == ui.count('L"COMBOBOX"'),
      'T2 UI v2.1 shared Edit/Combo/Trackbar/ColorPicker reuse is incomplete')
# T3: compact variable-height layer list + target menu popup.
check('LBS_OWNERDRAWVARIABLE' in ui and 'LBS_OWNERDRAWFIXED' not in ui and
      'case WM_MEASUREITEM:' in ui and 'DesiredLayerRowHeightPx(' in ui and
      'SyncLayerListItemHeights(' in ui and 'IDC_LAYER_TARGET_MENU' in ui and
      'kLayerRowHeightLogical = 42' in ui and 'kLayerRowSelectedHeightLogical = 76' in ui,
      'T3 variable-height compact layer list or target menu contract is incomplete')
# T4: three-part dynamic inspector white card, 8 selection states, zero post-hoc force-hide.
check('g_inspectorMetaRect' in ui and 'g_propertyCardRect' in ui and 'g_inspectorStatusRect' in ui and
      'DrawPsdInspectorChromeD2D' in ui and 'DrawPsdInspectorChromeGdi' in ui and
      'IDC_TEXT_ALIGN_LEFT' in ui and 'IDC_TEXT_ALIGN_CENTER' in ui and 'IDC_TEXT_ALIGN_RIGHT' in ui and
      'for (HWND control : {g_textNameLabel' not in ui and
      all(s in ui for s in (
          'PsdInspectorState::NoSelection', 'PsdInspectorState::TextLayer',
          'PsdInspectorState::PixelContainer', 'PsdInspectorState::ImageContentAdjust',
          'PsdInspectorState::SmartObject', 'PsdInspectorState::GroupLayer',
          'PsdInspectorState::AdjustmentLayer', 'PsdInspectorState::ProtectedLayer',
          'PsdInspectorState::EmptyLayer')),
      'T4 dynamic inspector white card or 8-state matrix is incomplete')
# T5: warm amber selection frame, 8 resize handles, layer capsule, and UiPalette history pane.
history_d2d = ui[ui.index('void DrawPsdHistoryD2D('):ui.index('void ResolveInspectorSyncStatus(')]
check(all(legacy not in ui for legacy in (
          'RGB(255, 186, 0)', 'RGB(255,186,0)',
          '1.0f, 186.0f / 255.0f, 0.0f', '1.0f, 186.0f/255.0f, 0.0f',
          '232.0f / 255.0f, 226.0f / 255.0f, 218.0f / 255.0f',
          '232.0f/255,226.0f/255,218.0f/255')),
      'T5 legacy hardcoded selection/history RGB colors remain in PsdQuickEdit')
check(all(sym in ui for sym in (
          'BuildPsdSelectionOverlay', 'DrawPsdSelectionOverlayD2D', 'DrawPsdSelectionOverlayGdi',
          'HitTestPsdResizeHandle', 'ComputeResizedContainer',
          'IDC_SIZENWSE', 'IDC_SIZENESW', 'IDC_SIZENS', 'IDC_SIZEWE')),
      'T5 unified selection overlay or 8-handle resize wiring is incomplete')
check(all(tok in history_d2d for tok in (
          'UiPalette::kBrandLightFill', 'UiPalette::kBrandLightBorder', 'UiPalette::kBrandLightText')),
      'T5 DrawPsdHistoryD2D is not aligned with UiPalette brand-light roles')
export_start = ui.index('void ExportImageModulePreview()')
export_end = ui.index('void StoreCurrentImageEdits() {', export_start)
export_body = ui[export_start:export_end]
check('bool any = g_doc->hasVisibilityEdit();' in export_body,
      'ExportImageModulePreview ignores visibility-only layer edits')
check('IDC_IMAGE_EXPORT_BITMAP_BUTTON' in ui and
      'qiewer::lucide::Icon::Download' in ui and
      'void ExportSelectedImageLayerBitmap()' in ui and
      'addReplaceButtonsRow(!ii.smartObject, L"框内替换", true);' in ui and
      'canRewriteSmartObjectBounds' in core and 'setSmartObjectBoundsTransform' in core and
      'addReplaceButtonsRow(canFreeSmart, canFreeSmart ? L"框内替换" : L"替换源（框内）", true);' in ui and
      'fontTone != PsdSemanticTone::Success' in ui and
      'bool textBoxTransaction = false;' in ui,
      'PixelContainer/SmartObject compact export icon, dual-mode replace buttons, font pill suppression, or text XYWH scrub contract is incomplete')
if errors:
    print('PsdQuickEdit static P0 contract: FAILED')
    for e in errors:
        print(' -', e)
    sys.exit(1)
print('PsdQuickEdit static P0 contract: OK')
