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

check('qiewer::editorshell::PsdActionStrip(compactBottom)' in ui,
      'PSD editor does not use the shared Editor Shell action strip helper')
check('actionStrip.exportWidth' in ui and
      'ActionSlot::Export' in ui and
      'move(g_imageExportButton' in ui,
      'PSD export button width/slot is not driven by ActionStrip.exportWidth')
check('constexpr ActionStrip PsdActionStrip(bool compact)' in theme and
      'kPrimaryActionWidth' in theme and 'kCompactPrimaryActionWidth' in theme,
      'Shared PSD action-strip width contract is incomplete')
check('kBottomControlInsetY' in ui and 'kControlHeight' in ui,
      'PSD bottom actions are not aligned to shared shell vertical metrics')
check('kRightPanelMinimumWidth' in ui and 'kRightPanelMaximumWidth' in ui,
      'PSD right-panel width is not bound to shared Editor Shell metrics')
check('RDW_INVALIDATE | RDW_NOERASE' in ui,
      'Routine PSD unified-surface redraw does not preserve no-erase flicker protection')
check('qiewer::editorshell::ResolveButtonVisual(' in ui and
      'qiewer::editorshell::DrawButtonFrame(' in ui,
      'PSD buttons do not reuse the borderless normal-viewer interaction palette')
check('if (tool == g_workspaceTool) return;' in ui,
      'Clicking the active PSD tool still relayouts/repaints the whole editor')
check('setVisible(g_dirtyStatus, false);' in ui,
      'PSD editor still renders the redundant detached dirty-status strip')
check('const int normalBottomW = 560;' in ui and
      'const int bottomW = std::min(w - 28, normalBottomW);' in ui,
      'PSD session actions are still split by an oversized empty footer')
# Full background erase is allowed for DPI-parent transitions, but ordinary layout/tool switching
# should not use it as a masking refresh strategy.
layout_start = ui.index('void Layout(')
layout_end = ui.index('LRESULT CALLBACK WndProc', layout_start)
layout = ui[layout_start:layout_end]
check('InvalidateRect(hwnd, nullptr, TRUE)' not in layout and 'RDW_ERASE' not in layout,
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
      'PostPsdOpenAsyncResult(job.notify, std::move(openResult));' in ui and
      'auto base = document->mergedPreview(job.previewEdge, note);' in ui and
      ui.index('PostPsdOpenAsyncResult(job.notify, std::move(openResult));') <
      ui.index('auto base = document->mergedPreview(job.previewEdge, note);') and
      'g_allUnifiedLayers = std::move(result->unifiedLayers);' in ui and
      'ApplyLayerFilterPreserveSelection(false);' in ui and
      '正在解析 PSD / PSB' in ui,
      'PSD document/layer UI is not committed before merged-preview hydration')
check('result->unifiedLayers = BuildUnifiedLayerRefs(*result->document);' in ui and
      ui.index('result->unifiedLayers = BuildUnifiedLayerRefs(*result->document);') <
      ui.index('PostPsdOpenAsyncResult(job.notify, std::move(openResult));'),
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
check('deferShowUntilReady' in ui and 'NotifyHostPsdReady(true);' in ui and
      'kMessageQuickEditReady' in read(ROOT / 'src' / 'psd_quick_edit.h'),
      'PSD editor cannot defer reveal until its first stable preview is ready')
core = read(ROOT / 'src' / 'psd_text_core.cpp')
check('bounded direct sampling' in core and 'bounded RLE row sampling' in core,
      'bounded PSD initial preview still hydrates complete RGB planes before downsampling')

if errors:
    print('PsdQuickEdit static P0 contract: FAILED')
    for e in errors:
        print(' -', e)
    sys.exit(1)
print('PsdQuickEdit static P0 contract: OK')
