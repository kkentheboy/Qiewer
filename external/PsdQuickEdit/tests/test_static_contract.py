from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT.parents[1]
errors = []

def read(path: Path):
    return path.read_text(encoding='utf-8', errors='replace')

def check(cond, msg):
    if not cond:
        errors.append(msg)

ui = read(ROOT / 'src' / 'psd_quick_edit_window.cpp')
theme = read(PROJECT / 'src' / 'editor_shell_theme.h')

check('qiewer::editorshell::BuildInspectorSplit' in ui and 'DrawHistoryPane' in ui,
      'PSD editor does not use the shared fixed inspector/history geometry')
check('g_saveOriginalButton,g_saveButton,g_imageExportButton' in ui and 'MF_POPUP' in ui,
      'PSD save/export actions are not reachable through the file submenu')
check('kBottomPanelHeight = 0' in theme and 'kToolButtonHeight' in ui and
      'g_undoButton,g_redoButton,g_moreCommandsButton,g_closeButton' in ui,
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
layout_start = ui.index('void Layout(')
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
      'LayerThumbKey(ref, revision, documentGeneration)' in ui,
      'PSD layer thumbnails are not protected against stale results after document replacement')

check('if (!g_fonts.empty()) PopulateFontCombo();' in ui and
      'if (g_fonts.empty()) {' in ui and
      'Font enumeration can be surprisingly expensive' in ui,
      'PSD entry still blocks WM_CREATE on full system-font enumeration')
check('WM_APP_PSD_OPEN_READY' in ui and
      'PsdOpenWorkerMain' in ui and 'QueuePsdOpenJob' in ui and
      ('THREAD_MODE_BACKGROUND_BEGIN' in ui or 'THREAD_PRIORITY_LOWEST' in ui) and
      'result->document = std::make_shared<TextDocument>(job.path);' in ui and
      '.detach()' not in ui[ui.index('void OpenPsd('):ui.index('bool ValidateFontsBeforeSave', ui.index('void OpenPsd('))],
      'PSD document parsing is not routed through a bounded latest-wins worker')
check('WM_APP_PSD_PREVIEW_READY' in ui and
      'PostPsdOpenResultIfCurrent(job, std::move(openResult))' in ui and
      'auto base = document->mergedPreview(job.previewEdge, note);' in ui and
      ui.index('PostPsdOpenResultIfCurrent(job, std::move(openResult))') <
      ui.index('auto base = document->mergedPreview(job.previewEdge, note);') and
      'g_allUnifiedLayers = std::move(result->unifiedLayers);' in ui and
      'ApplyLayerFilterPreserveSelection(false);' in ui and
      '正在解析 PSD / PSB' in ui,
      'PSD document/layer UI is not committed before merged-preview hydration')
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
check('g_doc->mergedPreview(previewEdge, note)' in ui and
      'g_doc->editedTextPreview(previewEdge, note)' in ui,
      'PSD UI-thread base preview can still request a full-resolution composite')
check('if (!job.document || stale()) continue;' in ui and
      'if (!hydratedNativeBase)' in ui and
      'exactResult->nativeBase' in ui,
      'PSD exact worker cannot lazily hydrate/reuse native merged truth')

check('constexpr size_t kWorkerCount = 2;' in ui and
      'g_layerThumbQueue' in ui and 'g_layerThumbQueue.push_front' in ui and
      '.detach()' not in ui[ui.index('void RequestLayerThumbAsync'):ui.index('std::shared_ptr<LayerThumbBitmap> CachedLayerThumb')],
      'PSD layer thumbnails still launch unbounded detached decode threads')
check('void StopPreviewWorker()' in ui and
      'g_previewPendingJob.reset();' in ui[ui.rindex('void StopPreviewWorker()'):ui.index('void ShutdownPreviewWorker()', ui.rindex('void StopPreviewWorker()'))] and
      '.join()' not in ui[ui.rindex('void StopPreviewWorker()'):ui.index('void ShutdownPreviewWorker()', ui.rindex('void StopPreviewWorker()'))],
      'PSD workspace close can still join a heavy exact-preview worker on the UI thread')
preview_worker = ui[ui.index('void PreviewWorkerMain()'):ui.index('void EnsurePreviewWorkerStarted()', ui.index('void PreviewWorkerMain()'))]
check('std::lock_guard<std::mutex> postLock(g_previewWorkerMutex);' in preview_worker and
      'g_previewGeneration.load(std::memory_order_relaxed) == job.generation' in preview_worker and
      'PostPreviewAsyncResult(job.notifyWindow, std::move(exactResult));' in preview_worker,
      'PSD exact-preview final stale check and PostMessage are not linearized with StopPreviewWorker')
check('PostPsdOpenResultIfCurrent' in ui and
      'PostPsdInitialPreviewIfCurrent' in ui and
      'std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);' in ui[ui.index('bool PostPsdOpenResultIfCurrent'):ui.index('void NotifyHostPsdReady')],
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
check('if (!batch) row(g_infoLabel, 44);' in ui,
      'PSD operation status is not placed on the existing workspace status surface')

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

if errors:
    print('PsdQuickEdit static P0 contract: FAILED')
    for e in errors:
        print(' -', e)
    sys.exit(1)
print('PsdQuickEdit static P0 contract: OK')
