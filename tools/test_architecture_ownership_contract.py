from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
IMAGE_LOAD = (ROOT / 'src' / 'image_load_runtime.h').read_text(encoding='utf-8')
EDIT_RUNTIME = (ROOT / 'src' / 'edit_workspace_runtime.h').read_text(encoding='utf-8')
PDF_RUNTIME = (ROOT / 'src' / 'pdf_session_runtime.h').read_text(encoding='utf-8')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
ARCH = ROOT / 'docs' / 'QIEWER_ARCHITECTURE_STANDARD.md'
LEDGER = ROOT / 'docs' / 'history' / 'PHASE0_10_MIGRATION_LEDGER.md'
OWNERSHIP = ROOT / 'docs' / 'QIEWER_OWNERSHIP_MATRIX.md'

# Phase 0/10 is retained historical evidence; current ownership authority remains ARCH/OWNERSHIP.
for path in (ARCH, LEDGER, OWNERSHIP):
    assert path.exists(), f'architecture evidence missing: {path.relative_to(ROOT)}'
arch_text = ARCH.read_text(encoding='utf-8')
ledger_text = LEDGER.read_text(encoding='utf-8')
ownership_text = OWNERSHIP.read_text(encoding='utf-8')
for token in ('ViewerPipelineRuntime', 'CompareSessionRuntime', 'PdfSessionRuntime',
              'SequenceSessionRuntime', 'EditWorkspaceRuntime', 'RecipeSaveRuntime'):
    assert token in arch_text, f'architecture owner undocumented: {token}'
for token in (
    'ordinary request eligibility: `ViewerPipelineRuntime`',
    'ordinary load/generation lifecycle: `ImageLoadRuntime`',
    'ordinary browse CPU/GPU cache policy: `ImageCacheRuntime`',
    'capability service / decoder / backend / worker client',
):
    assert token in arch_text, f'ordinary viewer ownership chain undocumented: {token}'
assert 'viewer_cache_controller' in ledger_text and 'viewer_pdf_controller' in ledger_text
for token in (
    '| PDF document open/page | `PdfSessionRuntime`',
    '| recipe save | `RecipeSaveRuntime`',
):
    assert token in ownership_text, f'async ownership row undocumented: {token}'

# Browse session has one source of truth for burst count, direction and fast mode.
for dead in ('navigationBurstCount_', 'lastNavigationDirection_', 'fastNavigationMode_'):
    assert dead not in MAIN, f'duplicate browse state returned: {dead}'
assert 'fasticc::BrowseNavigationState navigationState_{0u, 0, 1, false};' in MAIN
assert 'navigationState_ = fasticc::AdvanceBrowseNavigation(' in MAIN
for field in ('navigationState_.burstCount', 'navigationState_.lastDirection', 'navigationState_.fast'):
    assert field in MAIN, f'browse runtime field not used: {field}'

# Major async/session ownership that moved out of ViewerApp must stay moved.
for owner in (
    'fasticc::ViewerPipelineRuntime viewerPipeline_;',
    'fasticc::CompareSessionRuntime compareSession_;',
    'fasticc::PdfSessionRuntime pdfRuntime_;',
    'fasticc::EditWorkspaceRuntime editWorkspaceRuntime_;',
    'fasticc::RecipeSaveRuntime recipeSave_;',
):
    assert owner in MAIN, f'module owner missing: {owner}'

for source in (
    'src/viewer_pipeline_runtime.cpp',
    'src/compare_async_runtime.cpp',
    'src/pdf_async_runtime.cpp',
    'src/edit_workspace_runtime.cpp',
):
    assert source in CMAKE, f'production module not built: {source}'

assert 'fasticc::CloseAsyncOwners(' in MAIN

# Phase 1 zombie controllers must not return.
for stem in (
    'viewer_cache_controller', 'viewer_compare_controller', 'viewer_edit_controller',
    'viewer_navigation_controller', 'viewer_ocr_controller', 'viewer_pdf_controller',
    'viewer_sequence_controller', 'window_trace',
):
    for suffix in ('.h', '.cpp'):
        assert not (ROOT / 'src' / f'{stem}{suffix}').exists(), f'zombie source returned: {stem}{suffix}'

# PR02: runtime owners must not leak mutable worker/container/state ownership.
for raw in ('ForegroundWorkerThreads()', 'UpgradeWorkerThread()'):
    assert raw not in IMAGE_LOAD, f'ImageLoadRuntime raw worker ownership leaked again: {raw}'
assert 'RecipePreviewThreads()' not in EDIT_RUNTIME, 'EditWorkspaceRuntime raw preview thread ownership leaked again'
for behavior in (
    'StartForegroundWorker', 'JoinForegroundWorkers', 'StartUpgradeWorker', 'JoinUpgradeWorker',
    'StartRecipePreviewWorker', 'ReapFinishedRecipePreviewWorkers', 'CancelRecipePreviewSynchronousIo',
):
    assert behavior in IMAGE_LOAD + EDIT_RUNTIME, f'sealed runtime behavior API missing: {behavior}'

mutable_ref_accessor = re.compile(r'^\s*(?!const\s).*&\s+([A-Za-z_]\w*)\(\)\s+noexcept', re.MULTILINE)
pdf_mutable_refs = set(mutable_ref_accessor.findall(PDF_RUNTIME))
# Async is a nested behavior owner used by the shared lifecycle helper. TextTooltipText is
# stable Win32 tooltip backing storage; neither grants mutable session/container ownership.
assert pdf_mutable_refs <= {'Async', 'TextTooltipText'}, f'PdfSessionRuntime mutable refs leaked: {sorted(pdf_mutable_refs)}'
for behavior in (
    'SetPageSelectionActive', 'SetAllPagesSelected', 'SetPageSelected', 'SetSelectionAnchor',
    'AdvanceGalleryGeneration', 'AdvancePhotoshopGeneration', 'AdvanceExportGeneration',
    'SetZoom', 'SetFit', 'SetZoomScrubbing', 'SetGalleryScrollRow', 'SetWheelRemainder',
    'ClearThumbnailImages', 'PruneThumbnailImages', 'TakeThumbnailBitmaps',
    'ClearThumbnailGpuPromotionQueue', 'CancelGalleryOperation', 'CancelPhotoshopOperation',
    'CancelExportOperation',
):
    assert behavior in PDF_RUNTIME, f'PdfSessionRuntime behavior API missing: {behavior}'

for raw in ('ForegroundWorkerThreads()', 'UpgradeWorkerThread()', 'editWorkspaceRuntime_.RecipePreviewThreads()'):
    assert raw not in MAIN, f'ViewerApp reclaimed runtime worker ownership: {raw}'

print('PASS: Phase 0-10 architecture ownership and evidence contract')
