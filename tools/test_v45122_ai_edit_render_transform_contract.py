from pathlib import Path

root = Path(__file__).resolve().parents[1]
window = (root / 'external/AiElementEdit/src/ai_element_edit_window.cpp').read_text(encoding='utf-8')
document = (root / 'external/AiElementEdit/src/ai_element_document.cpp').read_text(encoding='utf-8')
document_h = (root / 'external/AiElementEdit/src/ai_element_document.h').read_text(encoding='utf-8')
worker = (root / 'external/AiElementEdit/src/ai_element_worker.cpp').read_text(encoding='utf-8')
worker_h = (root / 'external/AiElementEdit/src/ai_element_worker.h').read_text(encoding='utf-8')
runtime = (root / 'external/AiElementEdit/src/ai_pdfium_runtime.cpp').read_text(encoding='utf-8')
runtime_h = (root / 'external/AiElementEdit/src/ai_pdfium_runtime.h').read_text(encoding='utf-8')
model = (root / 'external/AiElementEdit/src/ai_element_model.h').read_text(encoding='utf-8')
cmake = (root / 'CMakeLists.txt').read_text(encoding='utf-8')
revision = (root / 'SOURCE_REVISION.txt').read_text(encoding='utf-8')

wm_destroy = window[window.find('case WM_DESTROY:'):window.find('case WM_NCDESTROY:')]

checks = {
    'viewport-only preview request': 'CurrentPreviewViewport' in window and 'RequestPreview(s.pageIndex, view.workspaceBounds' in window,
    'viewport region render API': 'RenderViewport(' in document_h and 'RenderAdjustedRegion(' in document and 'RenderConfiguredRegion(' in document,
    'viewport bitmap allocation': 'out.width = viewWidth;' in document and 'out.height = viewHeight;' in document,
    'progressive PDFium cancellation ABI': 'FPDF_IFSDK_PAUSE' in runtime_h and 'void* user = nullptr;' in runtime_h and 'NeedToPauseNow' in runtime_h,
    'progressive functions loaded': all(token in runtime for token in ('FPDF_RenderPageBitmap_Start','FPDF_RenderPage_Continue','FPDF_RenderPage_Close')),
    'in-flight preview cancellation': '&renderGeneration_, generation' in worker and 'CancelPreview()' in worker and 'renderGeneration_.fetch_add' in worker,
    'preview jobs coalesced': 'queued.kind == JobKind::Preview' in worker and 'jobs_.erase' in worker,
    'close detaches target before async join': 'worker->DetachTarget();' in wm_destroy and 'std::thread([worker = std::move(worker)]() mutable { worker->Stop(); }).detach();' in wm_destroy,
    'close does not synchronously join': 's->worker->Stop()' not in wm_destroy,
    'late worker posts guarded': 'std::atomic<HWND> target_' in worker_h and 'std::mutex postMutex_' in worker_h and 'target_.store(nullptr' in worker,
    'lazy layer tree': 'kTreeMaterializeLimit' in window and 'MaterializeTreeChildren' in window and 'TVN_ITEMEXPANDINGW' in window,
    'tree redraw batched': 'SendMessageW(s.tree,WM_SETREDRAW,FALSE,0);' in window and 'SendMessageW(s.tree,WM_SETREDRAW,TRUE,0);' in window,
    'spatial hit grid': 'hitGridByPage' in window and 'RebuildHitGridForPage' in window and 'HitGrid::kColumns' in window and 'HitGrid::kRows' in window,
    'id index': 'elementIndexByPage' in window and 'childrenByPage' in window,
    'incremental color row updates': 'UpdateTreeElementLabels' in window and 'ApplyFillChanges' in window,
    'pending color flush': 'FlushPendingColorEdit' in window and 'case WM_CLOSE: FlushPendingColorEdit' in window,
    'stable cluster source snapshot': 'clusterSourceColors' in window and 'clusterBaseColor' in window and 'RelativeClusterColor(sourceIt->second, base, target)' in window,
    'cluster shrink restores excluded source': '? RelativeClusterColor(sourceIt->second, base, target)' in window and ': sourceIt->second;' in window,
    'row export is singleton': 'BeginExportIds(*s, {found->second});' in window,
    'selection export is separate': 'BeginExportIds(s, s.selection);' in window,
    'region-only export': 'RenderIsolatedRegion(pageIndex, normalized, bounds, width, height, 0, 0, regionW, regionH' in document,
    'PDF object transform runtime': 'FPDFPageObj_Transform' in runtime and 'PageObjTransformFn' in runtime_h and 'supportsTransform' in model,
    'object drag/scale UI': 'BeginTransformDrag' in window and 'UpdateTransformDrag' in window and 'NudgeSelection' in window,
    'transform history inverse': 'InverseTransform' in window and 'HistoryEntry::Kind::Transform' in window,
    'worker transform serialization': 'TransformElements(std::uint32_t pageIndex' in worker_h and 'CancelQueuedPreviews();' in worker,
    'resize controls are deferred': 'BeginDeferWindowPos' in window and 'DeferWindowPos' in window and 'SWP_NOREDRAW' in window,
    'color semantics are explicit': 'L"CMYK*"' in window and 'L"Lab D65"' in window,
    'RECT arithmetic normalized before STL': all(token in window for token in ('PositiveInt(', 'RectWidthInt(', 'RectHeightInt(')),
    'old mixed RECT max patterns removed': all(token not in window for token in (
        'std::max(1, static_cast<int>(image.right - image.left))',
        'std::max(1, static_cast<int>(image.bottom - image.top))',
        'std::max(1, static_cast<int>(base.right - base.left))',
        'std::max(1, static_cast<int>(base.bottom - base.top))')),
    'zoom base scale avoids mixed min deduction': 'baseWidthScale < baseHeightScale ? baseWidthScale : baseHeightScale' in window,
}
failed = [name for name, ok in checks.items() if not ok]
if failed:
    raise SystemExit('QIEWER AI EDIT FULL-FIX CONTRACT FAILED\n- ' + '\n- '.join(failed))
print('PASS: Qiewer AI edit viewport/cancel/tree/color/export/transform contract')
for name in checks:
    print('- ' + name)
