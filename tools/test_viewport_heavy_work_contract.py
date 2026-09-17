from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')
EDIT_RUNTIME = (ROOT / 'src' / 'edit_workspace_runtime.h').read_text(encoding='utf-8')
COMPARE_RUNTIME = (ROOT / 'src' / 'compare_session_runtime.h').read_text(encoding='utf-8')

def section(begin: str, end: str) -> str:
    i = MAIN.find(begin); assert i >= 0, begin
    j = MAIN.find(end, i + len(begin)); assert j >= 0, end
    return MAIN[i:j]

# Automatic viewport-detail promotion has no state machine at all. An empty
# evaluator/timer would be dead code and a future hidden-decode regression point.
assert 'EvaluateCurrentViewportUpgrade' not in MAIN
assert 'kViewportUpgradeTimerId' not in MAIN

# Wheel gesture stays transform-first, suspends speculative prefetch, and may keep
# one useful demand-driven detail decode alive. Full/proxy demotion remains an
# explicit navigation/Fit boundary rather than happening on every wheel notch.
zoom = section('void StartSmoothZoom(', 'void FinishSmoothZoomImmediately(')
for token in ('PauseSpeculativePrefetchForViewportInteraction();',
              'RequestZoomDetailForTarget(zoomTarget_);'):
    assert token in zoom, token
for token in ('CancelPendingFullUpgrade();',
              'DemoteCurrentDetailToInteractiveProxyForGesture();',
              'ArmCurrentFullUpgrade'):
    assert token not in zoom, token

# Fit/100%/toggle/pan are also view-only. RAW pixels and an in-flight/ready
# native result remain reusable; only source/resource changes may discard them.
for begin, end in (
    ('void SetFitMode()', 'void SetActualSize()'),
    ('void SetActualSize()', 'void StartToggleFitActualZoom('),
    ('void StartToggleFitActualZoom(', 'void ToggleFitAndActual('),
    ('if (route == fasticc::PointerDownRoute::Pan) {', 'void HandleMouseMove('),
):
    body = section(begin, end)
    assert 'CancelPendingFullUpgrade();' not in body, begin
    assert 'DemoteCurrentDetailToInteractiveProxyForGesture();' not in body, begin

# Full source images must not evict the bounded normal browsing GPU proxy.
gpu_cache = section('bool CacheNormalGpuBitmap(', 'HRESULT CreateBitmapForImage(')
assert 'kMaximumInteractivePreviewEdge' in gpu_cache
assert '!image->displayProxy' in gpu_cache

# No speculative queue may restart during a live viewport interaction.
for begin, end in (
    ('void QueueTemporaryGroupPrefetch()', 'bool TemporaryGroupContainsPath('),
    ('void QueueNormalThumbnailBrowserPrefetch()', 'D2D1_RECT_F ComparePaneTargetDestinationRect'),
    ('void QueueCompareEmptyPickerPrefetch(int pane)', 'void DrawCompareEmptyPicker'),
    ('void QueueProactiveFolderPrefetch()', 'void QueueAdjacentPrefetch()'),
):
    body = section(begin, end)
    assert 'imageCache_.IsViewportPrefetchPaused()' in body, begin

prefetch_ready = section('void HandlePrefetchReady()', 'void HandlePrefetchFailed()')
assert 'imageCache_.IsViewportPrefetchPaused()' in prefetch_ready
for dead in ('UploadNormalAdjacentGpuBitmaps', 'kMessagePromoteAdjacentGpu',
             'kStartupGpuPreloadDelayTimerId'):
    assert dead not in MAIN, dead

# Recipe detail decode and compare detail decode have dedicated cancellable lanes.
assert 'std::vector<std::thread> recipePreviewThreads_' in EDIT_RUNTIME
assert 'InterruptRecipePreviewIo();' in section('void CancelPendingFullUpgrade()', 'void ArmCurrentFullUpgrade(')
recipe = section('void QueueRecipePreviewUpgrade(', 'void DispatchPendingFullUpgrade()')
assert 'editWorkspaceRuntime_.StartRecipePreviewWorker(' in recipe
assert 'auxiliaryThreads_.emplace_back' not in recipe
assert 'std::vector<CompareUpgradeThreadEntry> upgradeThreads_' in COMPARE_RUNTIME
assert 'CancelCompareDetailUpgradeIo(roleIndex);' in MAIN

# Compare Full detail must retain and restore an interactive proxy on wheel.
compare_zoom = section('void ZoomCompare(', 'void ClearComparePanes()')
assert 'DemoteCompareDetailToInteractiveProxiesForGesture();' in compare_zoom
assert 'compareSession_.InteractiveProxyImage()' in MAIN
assert 'compareSession_.InteractiveProxyBitmap()' in MAIN

# An explicit compare 100% request is one-shot. Once dispatched, layout/timer paths
# must not queue the same huge decode again, and layout changes discard Full state.
compare_queue = section('void QueueComparePaneUpgrade(', 'void MaybeUpgradeComparePane(')
assert 'compareSession_.BeginUpgradeRequest(index, sourceIdentity)' in compare_queue
assert 'actualSizePending_[index]=false;' in COMPARE_RUNTIME
compare_layout = section('void SetCompareLayout(', 'void SwitchHiddenComparePaneRole(')
assert 'CancelCompareDetailUpgradesForInteraction();' in compare_layout
assert 'DemoteCompareDetailToInteractiveProxiesForGesture();' in compare_layout
assert 'PauseSpeculativePrefetchForViewportInteraction();' in compare_layout
assert 'ArmViewportInteractionSettle(140u);' in compare_layout
compare_switch = section('void SwitchHiddenComparePaneRole(', '#include "split_ui.inc"')
assert 'CancelCompareDetailUpgradesForInteraction();' in compare_switch
assert 'DemoteCompareDetailToInteractiveProxiesForGesture();' in compare_switch
assert 'PauseSpeculativePrefetchForViewportInteraction();' in compare_switch
assert 'ArmViewportInteractionSettle(120u);' in compare_switch

# Async color-management completion must not rebuild all D2D textures mid-gesture.
monitor_ready = section('void HandleMonitorColorRefreshReady(', 'void QueueMonitorColorRefresh(')
assert 'imageCache_.IsViewportPrefetchPaused()' in monitor_ready
assert 'monitorColorRefreshDeferred_' in monitor_ready

# Swapping proxy/detail for the same visible source must reuse cached file identity
# instead of synchronously stat-ing the file again on the UI thread.
file_info = section('void RefreshCurrentImageFileInfo(', 'void DrawNavigationMetadataBand(')
assert 'displayedSourceIdentity_' in file_info
assert 'CachedFolderIdentity(path)' in file_info
assert 'QueryFileIdentity(path)' not in file_info

# DPI/display changes can invalidate render/color resources and still cancel Full
# work. Ordinary resize changes only the view transform: keep the current raster
# decode/recipe replay alive and let the shared stable-commit gate defer upload.
for begin, end in (
    ('case WM_DPICHANGED:', 'case WM_SIZE:'),
    ('case WM_DISPLAYCHANGE:', 'case WM_EXITSIZEMOVE:'),
):
    body = section(begin, end)
    for token in (
        'CancelPendingFullUpgrade();',
        'CancelCompareDetailUpgradesForInteraction();',
        'PauseSpeculativePrefetchForViewportInteraction();',
        'DemoteCurrentDetailToInteractiveProxyForGesture();',
        'DemoteCompareDetailToInteractiveProxiesForGesture();',
    ):
        assert token in body, f'{begin}: {token}'

resize = section('case WM_SIZE:', 'case WM_MOVE:')
assert 'CancelPendingFullUpgrade();' not in resize
assert 'NextRecipePreviewGeneration();' not in resize
assert 'PauseSpeculativePrefetchForViewportInteraction();' in resize
assert 'CancelCompareDetailUpgradesForInteraction();' in resize
assert 'DemoteCompareDetailToInteractiveProxiesForGesture();' in resize
assert 'DemoteCurrentDetailToInteractiveProxyForGesture();' not in resize

# Lost mouse capture cannot leave speculative work permanently paused.
capture = section('case WM_CAPTURECHANGED:', 'case WM_CLOSE:')
assert 'lostViewportPan' in capture
assert 'ArmViewportInteractionSettle(80u);' in capture

print('PASS: viewport interaction keeps demand detail bounded and defers heavy upload')
