from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')

# Browse session has one source of truth for burst count, direction and fast mode.
for dead in ('navigationBurstCount_', 'lastNavigationDirection_', 'fastNavigationMode_'):
    assert dead not in MAIN, f'duplicate browse state returned: {dead}'
assert 'fasticc::BrowseNavigationState navigationState_{0u, 0, 1, false};' in MAIN
assert 'navigationState_ = fasticc::AdvanceBrowseNavigation(' in MAIN
for field in ('navigationState_.burstCount', 'navigationState_.lastDirection', 'navigationState_.fast'):
    assert field in MAIN, f'browse runtime field not used: {field}'

# Major async ownership that has already moved out of ViewerApp must stay moved.
for owner in (
    'fasticc::ViewerPipelineRuntime viewerPipeline_;',
    'fasticc::CompareSessionRuntime compareSession_;',
    'fasticc::PdfSessionRuntime pdfRuntime_;',
    'fasticc::EditWorkspaceRuntime editWorkspaceRuntime_;',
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

print('PASS: architecture ownership contract')
