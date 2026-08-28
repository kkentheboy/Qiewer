from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
ARCH = ROOT / 'docs' / 'QIEWER_ARCHITECTURE_STANDARD.md'
LEDGER = ROOT / 'docs' / 'PHASE0_10_MIGRATION_LEDGER.md'
ASYNC_MATRIX = ROOT / 'docs' / 'ASYNC_OWNERSHIP_MATRIX.md'

# Phase 0/10 evidence is part of the repository contract, not an external handoff note.
for path in (ARCH, LEDGER, ASYNC_MATRIX):
    assert path.exists(), f'architecture evidence missing: {path.relative_to(ROOT)}'
arch_text = ARCH.read_text(encoding='utf-8')
ledger_text = LEDGER.read_text(encoding='utf-8')
async_text = ASYNC_MATRIX.read_text(encoding='utf-8')
for token in ('ViewerPipelineRuntime', 'CompareSessionRuntime', 'PdfSessionRuntime',
              'SequenceSessionRuntime', 'EditWorkspaceRuntime', 'RecipeSaveRuntime'):
    assert token in arch_text, f'architecture owner undocumented: {token}'
assert 'Navigation -> ViewerPipelineRuntime / ImageLoadRuntime -> decoder -> ImageCacheRuntime' in arch_text
assert 'viewer_cache_controller' in ledger_text and 'viewer_pdf_controller' in ledger_text
assert 'recipe disk save' in async_text and 'PDF page preview' in async_text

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
    'fasticc::RecipeSaveRuntime recipeSaveRuntime_;',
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

print('PASS: Phase 0-10 architecture ownership and evidence contract')
