from pathlib import Path
import sys
import runpy

ROOT = Path(__file__).resolve().parents[1]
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
ui = read('src/ai_element_edit_window.cpp')
native = read('src/ai_native_pdf_bridge.cpp')

check('AiRectF artboardBounds{};' in model, 'AiPageSnapshot does not preserve real artboard bounds')
for token in ['FPDFPage_GetMediaBox','FPDFPage_SetMediaBox','FPDFPage_GetCropBox','FPDFPage_SetCropBox']:
    check(token in runtime_cpp, f'PDFium page-box API not dynamically resolved: {token}')
check('HasPageBoxEditing()' in runtime_h, 'Page-box capability guard missing')
check('const AiRectF& workspaceBounds' in doc_h and 'const AiRectF& workspaceBounds' in worker_h,
      'Workspace bounds are not carried through document/worker APIs')
check('pageSetMediaBox' in doc and 'pageSetCropBox' in doc and 'restorePageBoxes' in doc,
      'Expanded workspace render does not temporarily expand and restore PDF page boxes')
check('当前 pdfium.dll 不支持渲染画板外 AI 内容' in doc,
      'Old PDFium failure is not distinguished from an empty AI document')
check('VisibleWorkspaceBounds' in doc and 'CurrentWorkspaceBounds' in ui,
      'Visible artwork workspace calculation missing')
check('!element.state.visible || !element.state.bounds.Valid() || !element.children.empty()' in doc and
      'bool effectivelyVisible = true;' in doc and 'if (effectivelyVisible) out = UnionRect(out, element.state.bounds);' in doc,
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
check('for (const auto& row : properties)' in ui and
      'RedrawWindow(row.first, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE)' in ui,
      'AI moved property controls can retain pixels from the previous tool')
check('ParsePages' in doc and 'EnumerateElements' in doc and
      'AiElementDocument::Open(path, result->error, true)' in worker,
      'Vector page open and editable element indexing are not separated')
check('kMessageAiIndexReady' in worker_h and 'AdoptIndexedDocument' in worker and
      'AI 矢量内容已就绪 · 正在建立元素索引' in ui,
      'Asynchronous element index handoff is not visible or adoptable')
check('kTimerLogoLoading' in ui and 'DrawLoadingLogoMark' in ui and 'LoadingLogoProgress' in ui and '#FFD373' in ui,
      'AI first-frame loading state does not use the animated Qiewer logo mark')


check('_ZStandard_Data' in native and 'ZSTD_decompress' in native and '/Subtype /Form' in native,
      'AIPrivateData native-vector recovery is missing')
check('needNativeRecovery = !doc->HasPageObjects();' in doc and 'BuildNativeIllustratorPdf(path, native, nativeError)' in doc,
      'Empty PDF-compatible AI pages are not recovered from native Illustrator data')
check('AiRectF initialArtworkBounds{};' in model and 'page->initialArtworkBounds' in ui,
      'Recovered outside-artboard artwork cannot drive the first viewport')

# F8: PNG export must encode only into a request-owned sibling and publish
# through the shared object-bound transaction. A failed WIC operation must not
# delete a pre-existing user destination by path.
save_png = doc[doc.index('bool AiElementDocument::SavePng'):doc.index('bool AiElementDocument::SaveSelectionPng')]
check('DeleteFileW' not in save_png,
      'PNG encoder still deletes an output path after failure')
for token in ('CREATE_NEW', 'CleanupOwnedPngStage', 'QueryFileIdentity',
              'SameFileIdentity', 'FileCommitTransaction::ReplaceSource',
              'FileCommitTransaction::PublishNew', 'stage->path'):
    check(token in worker, f'AI PNG export transaction token missing: {token}')
check('AiExportAuthorization' in worker_h and 'sourceIdentity' in worker_h and
      'targetIdentity' in worker_h and 'targetExists' in worker_h,
      'AI worker does not carry the UI export authorization')
check('CaptureSourceExportAuthorization' in ui and
      'CaptureExportAuthorization' in ui and
      'FileIdentityQuerySite::Ui' in ui and
      '不能将 AI 元素导出到源文件或其物理别名' in ui,
      'AI UI does not capture/reject source and target physical identities')
if errors:
    print('AiElementEdit static P0 contract: FAILED')
    for e in errors:
        print(' -', e)
    sys.exit(1)
print('AiElementEdit static P0 contract: OK')

# Keep the focused export checks inside the existing CTest entrypoint.
runpy.run_path(str(Path(__file__).with_name("test_png_export_commit_contract.py")))
