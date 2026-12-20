from pathlib import Path
import sys
import runpy

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT.parents[1] / 'tools'))
from viewer_app_source import read_source_with_includes

errors = []

def read(rel):
    return (ROOT / rel).read_text(encoding='utf-8', errors='replace')

def check(cond, msg):
    if not cond:
        errors.append(msg)

model = read('src/ai_element_model.h')
runtime_h = read('src/ai_pdfium_runtime.h')
runtime_cpp = read('src/ai_pdfium_runtime.cpp')
doc_h = read('src/ai_element_document.h')
doc = read('src/ai_element_document.cpp')
worker_h = read('src/ai_element_worker.h')
worker = read('src/ai_element_worker.cpp')
ui = read_source_with_includes('src/ai_element_edit_window.cpp', ROOT)
native = read('src/ai_native_pdf_bridge.cpp')
core_selftest = read('tests/core_selftest.cpp')

check('AiRectF artboardBounds{};' in model, 'AiPageSnapshot does not preserve real artboard bounds')
for token in ['FPDFPage_GetMediaBox','FPDFPage_SetMediaBox','FPDFPage_GetCropBox','FPDFPage_SetCropBox']:
    check(token in runtime_cpp, f'PDFium page-box API not dynamically resolved: {token}')
check('HasPageBoxEditing()' in runtime_h, 'Page-box capability guard missing')
check('std::recursive_mutex' in runtime_h and 'PdfiumExecutionGuard' in runtime_h and
      'PdfiumExecutionGuard execution;' in runtime_cpp,
      'PDFium load/init/destroy are not covered by the shared execution guard')
check('PdfiumExecutionGuard execution;' in doc and
      'bool AiElementDocument::RenderAdjustedRegion' in doc and
      'IsEffectivelyVisible(pageIndex, e)' in doc,
      'AI document render/mutation paths do not use the shared PDFium execution lane')
check('PdfiumExecutionGuard execution;' in worker and
      'public retained renderer can build its neutral shadow' in worker,
      'AI worker does not serialize the retained/legacy PDFium entry point')
check('bool AiElementDocument::IsEffectivelyVisible' in doc and
      'const std::size_t maximumHops = page.elements.size();' in doc and
      'return parentId == 0;' in doc,
      'AI element visibility does not conservatively bound malformed parent chains')
check('const AiRectF& workspaceBounds' in doc_h and 'const AiRectF& workspaceBounds' in worker_h,
      'Workspace bounds are not carried through document/worker APIs')
check('pageSetMediaBox' in doc and 'pageSetCropBox' in doc and 'restorePageBoxes' in doc,
      'Expanded workspace render does not temporarily expand and restore PDF page boxes')
check('当前 pdfium.dll 不支持渲染画板外 AI 内容' in doc,
      'Old PDFium failure is not distinguished from an empty AI document')
check('VisibleWorkspaceBounds' in doc and 'CurrentWorkspaceBounds' in ui,
      'Visible artwork workspace calculation missing')
check('!element.state.visible || !element.state.bounds.Valid() || !element.children.empty()' in doc and
      'bool effectivelyVisible = true;' in doc and
      'if (effectivelyVisible) out = UnionRect(out, element.state.bounds);' in doc,
      'Document workspace can still drop visible orphan leaves when PDFium omits a Form/Group wrapper')
check('Illustrator/PDF object trees can contain an orphaned leaf' in ui and
      'bool effectivelyVisible = true;' in ui and 'if (effectivelyVisible) out = UnionRect(out, element.bounds);' in ui,
      'UI artwork bounds can still drop visible orphan leaves when PDFium omits a Form/Group wrapper')
check('document_->RenderViewport(pageIndex, workspaceBounds' in worker,
      'Interactive AI preview no longer re-renders the vector/PDF source for the current viewport')
check('!s.opened && s.hostImageRectValid' in ui,
      'Host entry image rect still owns AI aspect after the document opens')
check('SnapshotArtboardBounds' in ui and 'VisibleArtworkTreeBounds' in ui,
      'Artboard/artwork view bounds are not separated')
check('std::clamp(targetScale / std::max(0.0001, baseScale), 0.01, 4096.0)' in ui,
      'Far-outside/huge-coordinate artwork cannot be zoomed to a usable fit')
check('PageBoundsToClientRect(s, e->bounds)' in ui,
      'Selection overlay still assumes a 0..artboard coordinate system')
check('grid.coordinateBounds' in ui,
      'Hit grid still assumes all object coordinates lie inside the artboard')
check('RenderIsolatedRegion(pageIndex, normalized, bounds, width, height, 0, 0' in doc,
      'Selection export still clips rendering to the original artboard')
render_selection = doc[doc.index('bool AiElementDocument::RenderSelection'):doc.index('bool AiElementDocument::SavePng')]
check('bounds.left / page.widthPoints' not in render_selection and 'bounds.right / page.widthPoints' not in render_selection,
      'Selection export still clamps outside objects through artboard-relative crop math')
check('FPDFPageObj_GetMatrix' in runtime_cpp and 'PageObjGetMatrixFn' in runtime_h,
      'Nested Form object matrices are not resolved from PDFium')
check('AffineMatrix containerToPage{};' in doc_h and
      'childContainerToPage = Compose(containerToPage, formToContainer);' in doc,
      'Nested Illustrator Form coordinates are not accumulated into page space')
check('record.state.bounds = TransformRect(AiRectF{left, bottom, right, top}, containerToPage);' in doc,
      'Nested object bounds are not normalized to page coordinates')
check('AiRectF out = record.state.bounds;' in doc and
      'for (const auto child : record.children) out = UnionRect(out, self(self, child));' in doc,
      'Group export drops the Form page-space bounds fallback')
check('AiRectF out = element->bounds;' in ui and
      'out = UnionRect(out, VisibleSubtreeBounds(s, child));' in ui,
      'UI Fit Artwork can still discard the Form page-space bounds fallback')
check('Compose(pageToContainer,' in doc and 'Compose(pageTransform, element->containerToPage)' in doc,
      'Nested element transforms are not converted from page space into container space')
check('belongsToSelection' in render_selection and 'adjusted = NormalizeSelection(pageIndex, adjusted);' in render_selection,
      'Group/multi export can silently drop software adjustments on selected descendants')
check('SetAllActive(page, false);' in render_selection and 'RestoreBaseVisibility(page);' in render_selection,
      'Adjusted selection export does not isolate/restore PDF object visibility safely')
check('kIdFitArtwork' in ui and 'L"内容居中"' in ui and 'L"适应内容"' in ui,
      'Content-centric fit controls are missing')
check('BeginExportGroupChildren' in ui and 'ExportSeparate' in worker and 'ExportMerged' in worker,
      'Single/group-children/multi export paths are not all wired')
project_root = ROOT.parents[1]
theme = (project_root / 'src' / 'editor_shell_theme.h').read_text(encoding='utf-8', errors='replace')
check('editorshell::BuildInspectorSplit' in ui and 'DrawHistoryPane' in ui,
      'AI editor is not using the shared fixed inspector/history geometry')
check('editorshell::ResolveButtonVisual(' in ui and 'editorshell::DrawButtonFrame(' in ui,
      'AI buttons do not reuse the borderless normal-viewer interaction palette')
check('if (mode == s.toolMode)' in ui,
      'Clicking the active AI tool still relayouts/repaints the whole editor')
check('s.topPanelRect = RECT{};' in ui and 'editorshell::kInspectorWidth' in ui and 's.propertyScrollMaximum' in ui and
      's.bottomPanelRect = RECT{};' in ui and 's.moreCommandsButton' in ui and
      'properties.push_back({s.status, 48})' in ui,
      'AI contextual/session bars still expand into redundant full-width chrome')
check('kBottomPanelHeight = 0' in theme and 'kHistoryHeaderHeight' in theme and 'ToolGlyph::Undo' in ui,
      'Shared icon rail/history geometry is incomplete')
check('if (artwork.Valid()) {' in ui and 'FitBounds(s, artwork);' in ui and
      'return SnapshotArtboardBounds(*page);' in ui,
      'AI viewport is not content-first with artboard-only fallback')
selection_union = ui[ui.index('AiRectF SelectionUnionBounds'):ui.index('void FitBounds')]
check('VisibleSubtreeBounds(s, id)' in selection_union,
      'Selection union still trusts stale group bounds instead of visible subtree bounds')

check('SendMessageW(hwnd,WM_CLOSE,0,0)' in ui and 'case WM_KILLFOCUS:' in ui and 's->spaceDown = false;' in ui,
      'AI Esc/focus-loss shortcut state cleanup is incomplete')
check('bool CancelPendingColorEdit(WorkspaceState& s)' in ui and
      'SetWindowSubclass(s.colorValueEdit, ColorInputSubclassProc' in ui and
      'SetWindowSubclass(s.colorFormatCombo, ColorInputSubclassProc' in ui and
      'CB_GETDROPPEDSTATE' in ui and
      'if (CancelPendingColorEdit(*s)) return 0;' in ui,
      'AI color Edit/Combo Escape routing does not cancel pending input before close')
check('if (!s->colorApplyPending) return 0;' in ui and
      's.colorApplyPending = false;' in ui and
      'SyncColorControls(s);' in ui,
      'AI cancelled color debounce can still commit a queued timer result')
check('void RestoreTransformBounds(WorkspaceState& s,' in ui and
      'RestoreTransformBounds(s, changes);' in ui and
      'RestoreTransformBounds(s, s.pendingTransformTransaction->changes);' in ui,
      'AI Escape transform cancellation must restore the captured live bounds')
check('for (const auto& row : properties)' in ui and
      'for (HWND control : {row.control, row.label, row.swatch})' in ui and
      'RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE)' in ui,
      'AI moved property controls can retain pixels from the previous tool')
check('ParsePages' in doc and 'EnumerateElements' in doc and
      'AiElementDocument::Open(path, result->error, true)' in worker,
      'Vector page open and editable element indexing are not separated')
stop_body = worker[worker.index('void AiElementWorker::Stop'):worker.index('void AiElementWorker::DetachTarget')]
check('thread_.joinable()' in stop_body and 'indexThread_.joinable()' in stop_body and
      stop_body.index('thread_.join()') > stop_body.index('stopIndex_.store') and
      stop_body.index('indexThread_.join()') > stop_body.index('stopIndex_.store'),
      'AI worker joins can still wait for PDFium while holding the queue lock')
close_body = ui[ui.index('void StopWorkerForClose'):ui.index('void HandleAiExportPayload', ui.index('void StopWorkerForClose'))]
check('struct AiTrackedStopper' in ui and
      'worker->DetachTarget();' in close_body and
      'std::thread([tracked]' in close_body and
      '.detach()' not in close_body and
      'finished.store(true, std::memory_order_release);' in close_body and
      'CloseAiExportTransport(s.exportMailbox)' in close_body,
      'AI close still detaches an untracked producer or closes export transport before Stop')
check('void ShutdownNativeExecution() noexcept' in ui and
      'entry->stopper.join()' in ui and
      'entry->worker.reset();' in ui and
      'CloseAiExportTransport(entry->exportMailbox);' in ui and
      'ShutdownNativeExecution();' in core_selftest,
      'AI native shutdown has no final join-then-mailbox-drain owner path')
check('void ReapFinishedNativeExecution() noexcept' in ui and
      'entry->finished.load(std::memory_order_acquire)' in ui and
      'iterator = g_aiTrackedStoppers.erase(iterator);' in ui and
      'ReapFinishedNativeExecution();' in ui[ui.index('HWND Open('):],
      'AI completed native stoppers are not reaped before a later workspace open')
thread_main = worker[worker.index('void AiElementWorker::ThreadMain'):worker.index('void AiElementWorker::Open')]
check('job.fn()' in thread_main and 'std::unique_lock<std::mutex> lock(mutex_)' in thread_main,
      'AI worker still executes document work under its queue lock')
check('kMessageAiIndexReady' in worker_h and 'AdoptIndexedDocument' in worker and
      'AI 矢量内容已就绪 · 正在建立元素索引' in ui,
      'Asynchronous element index handoff is not visible or adoptable')
check('kTimerLogoLoading' in ui and 'DrawLoadingLogoMark' in ui and 'LoadingLogoProgress' in ui and '#FFD373' in ui,
      'AI first-frame loading state does not use the animated Qiewer logo mark')

ai_font_recreate = ui[ui.index('void RecreateUiFont(WorkspaceState& s) {'):
                      ui.index('void SetStatus(WorkspaceState& s, const std::wstring& text) {')]
check('HFONT replacement = CreateFontW' in ai_font_recreate and
      'ApplyWorkspaceFonts(s);' in ai_font_recreate and
      ai_font_recreate.index('CreateFontW') < ai_font_recreate.index('ApplyWorkspaceFonts(s);') <
      ai_font_recreate.index('DeleteObject(previous);') and
      'if (!replacement) return;' in ai_font_recreate,
      'AI DPI font replacement must keep the old HFONT until every native control has accepted the new one')
check('d2dColor(editorshell::kBrandAccent)' in ui and
      'CreatePen(PS_SOLID, std::max(1, UiPx(s.hwnd, 2)), editorshell::kBrandAccent)' in ui and
      'CreateSolidColorBrush(d2dColor(editorshell::kBrandAccent), s.d2dTransformBrush' in ui and
      'HPEN transformPen = CreatePen(PS_SOLID, std::max(1, UiPx(s.hwnd, 1)), editorshell::kBrandAccent)' in ui,
      'AI object selection and transform outlines must use the shared brand accent in D2D and GDI')
check('SetTextColor(interopDc, editorshell::kTextSecondary)' in ui and
      'SetTextColor(dc, editorshell::kTextSecondary)' in ui and
      'RGB(82, 82, 82)' not in ui,
      'AI loading/error copy must use the shared secondary text role rather than the icon color')


check('_ZStandard_Data' in native and 'ZSTD_decompress' in native and '/Subtype /Form' in native,
      'AIPrivateData native-vector recovery is missing')
check('needNativeRecovery = !doc->HasPageObjects();' in doc and 'BuildNativeIllustratorPdf(path, native, nativeError)' in doc,
      'Empty PDF-compatible AI pages are not recovered from native Illustrator data')
check('AiRectF initialArtworkBounds{};' in model and 'page->initialArtworkBounds' in ui,
      'Recovered outside-artboard artwork cannot drive the first viewport')

# File publication safety: keep these checks in the existing AI contract
# entry rather than creating a second gate for the same production path.
check('FileHandleStream' in doc and 'InitializeFromIStream(fileStream)' in doc,
      'AI PNG export does not use the owned creator HANDLE stream')
check('InitializeFromFilename' not in doc,
      'AI PNG export still lets WIC reopen a mutable pathname')
check('DeleteFileW(outputPath.c_str())' not in doc,
      'AI PNG export still deletes a final pathname after failure')
check('CREATE_NEW' in doc and 'QueryFileHandleIdentity(creator.value)' in doc and
      'FlushFileBuffers(creator.value)' in doc,
      'AI PNG export lacks creator identity and durable flush checks')
check('FileCommitTransaction::PublishNew' in doc and
      'FileCommitTransaction::ReplaceSource' in doc,
      'AI PNG export does not use identity-bound publication paths')
check('source_.path' in doc and 'SamePhysicalFileObject(sourceIdentity' in doc,
      'AI PNG production API does not reject replacement of the source object')
check('RetainOwnedStageIfPresent' in doc and 'RetainUnknownStage' in doc and
      'GetFileAttributesW' in doc and 'retainedStageIdentityUnknown' in doc_h,
      'AI export failure does not retain only verified or explicitly unknown stage diagnostics')
check('OFN_OVERWRITEPROMPT' not in ui and 'expectedIdentity' in ui and
      '覆盖当前已核验的目标对象' in ui,
      'AI overwrite authorization is still only a common-dialog pathname prompt')
check('SourceIdentityStillCurrent' in ui and 'sourceIdentity' in ui and
      'AI 源文件身份已变化，未导出' in ui,
      'AI export does not revalidate the source identity at the UI boundary')
check('FILE_SHARE_READ, nullptr, OPEN_EXISTING' in ui,
      'AI overwrite authorization must deny writes while the selected target is confirmed')
check('SamePhysicalFileObject' in ui and 'volumeSerialNumber' in ui and 'fileIndex' in ui,
      'AI UI source-alias protection must compare the physical file object')
prepare_photoshop = worker[worker.index('void AiElementWorker::PreparePhotoshop'):
                             worker.index('void AiElementWorker::PostOpen')]
check('remove_all' not in prepare_photoshop,
      'Photoshop export still recursively removes an unknown output directory')
check('remove_all' not in worker,
      'AI worker still recursively removes an unverified Photoshop directory')
check('IsPublishCollision' in worker and 'attempt != 3u' in worker,
      'AI separate/Photoshop export has no bounded re-encode collision retry')
check('cancelGeneration' in doc_h and 'RenderCancelled(cancelGeneration' in doc and
      '&renderGeneration_' in worker,
      'AI export has no render-generation cancellation probe before publication')
check('publication.error' in doc and 'warning' in worker_h and
      '已交给 Photoshop 启动链' in ui,
      'AI committed-with-warning result is not carried to the UI')
check('PublishRetained' in worker and 'static_cast<LPARAM>(id)' in worker and
      '->Take(id)' in ui and '->TakeOldest()' in ui and
      'delete reinterpret_cast<detail::AiExportResult*' not in ui,
      'AI export completion still uses an owning raw-pointer message transport')
check('BuildSyntheticAiPdf' in core_selftest and
      'synthetic regression PDF-compatible AI' in core_selftest and
      'FindExplicitRealAiSample' in core_selftest and
      'real sample' in core_selftest,
      'AI export behavior coverage must execute a synthetic fixture and report optional real-sample status')
check('CheckAiEscKeyboardBehavior' in core_selftest and
      'ReplaceAiColorEditByKeyboard' in core_selftest and
      'SendMessageW(workspace, WM_KEYDOWN, VK_ESCAPE' in core_selftest and
      'SendMessageW(colorEdit, WM_KEYDOWN, VK_ESCAPE' in core_selftest and
      'CB_SHOWDROPDOWN' in core_selftest and
      'AiCloseRouteSubclassProc' in core_selftest,
      'AI Escape behavior must be exercised through the parent/Edit/Combo Win32 message routes')
if errors:
    print('AiElementEdit static P0 contract: FAILED')
    for e in errors:
        print(' -', e)
    sys.exit(1)
print('AiElementEdit static P0 contract: OK')

# Keep the focused export checks inside the existing CTest entrypoint.
runpy.run_path(str(Path(__file__).with_name("test_png_export_commit_contract.py")))
