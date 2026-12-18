from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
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
for token in ('PauseSpeculativePrefetchForViewportInteraction(',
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

# GPU warming has its own deliberately narrow near-neighbour authority.
# Before the 180 ms quiet gate only +/-1 may upload; after settle the order is
# forward1 -> reverse1 -> forward2 -> reverse2. The wider CPU working set remains
# independently hardware-adaptive and forward-biased.
hot_ring = section('size_t WarmSettledBrowseGpuHotRing(', 'void HandlePrefetchReady()')
assert 'const bool quietSettled' in hot_ring
assert 'warmNow - navigationState_.lastTickMs >= kBrowseExpandedPrefetchSettleMs' in hot_ring
assert 'std::vector<int>{direction, -direction, direction * 2, -direction * 2}' in hot_ring
assert 'std::vector<int>{direction, -direction}' in hot_ring
assert 'BuildSettledWorkingSetOffsets(direction, 2u, 2u)' not in hot_ring
assert 'const int offsets[]' not in hot_ring

# Pathological ultra-large progressive CMYK JPEGs are the one discrete-tap
# exception: they get a longer settle grace and are forbidden from Fit's idle
# Native lane because jpeg_start_decompress is not promptly cancellable.
assert 'constexpr UINT kPathologicalJpegTapSettleMs = 260u;' in MAIN
assert 'ArmBrowseSettleTimer(kPathologicalJpegTapSettleMs);' in MAIN
dispatch_upgrade = section('void DispatchPendingFullUpgrade()', 'void HandleRecipePreviewReady(')
assert 'pendingUpgrade.idleDetailCache && PathologicalProgressiveCmykJpeg(path)' in dispatch_upgrade
assert 'JPEG_IDLE_NATIVE_SKIP' in dispatch_upgrade

# Full source images use a separate short-lived Native GPU residency slot, so
# caching Native cannot overwrite the bounded browsing proxy for the same path.
gpu_cache = section('bool CacheNormalGpuBitmap(', 'HRESULT CreateBitmapForImage(')
assert 'nativeDetail' in gpu_cache
assert 'PeekNativeGpuFrame' in gpu_cache
assert 'PeekGpuFrame' in gpu_cache
assert 'entry.nativeDetail = nativeDetail;' in gpu_cache

# A fast A -> B -> A presents the retained ViewportReady proxy first. Native
# cache reuse is still Native work: in Fit it must pass the same 800 ms idle gate
# as a new full decode, because the full-resolution GPU replacement can consume
# enough bandwidth to disturb the next navigation. Explicit detail demand may
# reuse the same cache immediately.
settle = section('bool ScheduleCurrentNativeCacheHitIfAvailable()', 'void EndBrowseKeyHold(')
assert 'LookupNativeCpuImage(LogicalCacheKey(path), currentIdentity)' in settle
assert 'SchedulePendingFullResolutionCommit(std::move(ready));' in settle
assert 'constexpr UINT kSettledNativeUpgradeDelayMs = 800;' in MAIN
promote = section('void PromoteSettledBrowsePreviewIfNeeded()', 'void EndBrowseKeyHold(')
fit_start = promote.find('if (fitMode_ && ViewportPrefetchPolicy(path))')
fit_end = promote.find('// Non-Fit quality replacement remains demand-driven.', fit_start)
assert fit_start >= 0 and fit_end > fit_start
fit_branch = promote[fit_start:fit_end]
assert 'MaybeScheduleIdleRasterNative();' in fit_branch
assert 'ScheduleCurrentNativeCacheHitIfAvailable()' not in fit_branch
non_fit = promote[fit_end:]
assert 'ScheduleCurrentNativeCacheHitIfAvailable()' in non_fit
assert 'ArmCurrentFullUpgrade(kSettledNativeUpgradeDelayMs, 0u)' in non_fit
idle_scheduler = section('void MaybeScheduleIdleRasterNative()', 'bool CurrentSettledProxyNeedsNativeUpgrade()')
assert 'ArmCurrentFullUpgrade(kSettledNativeUpgradeDelayMs, 0u, true);' in idle_scheduler
dispatch = section('void DispatchPendingFullUpgrade()', 'void HandleRecipePreviewReady(')
idle_guard_pos = dispatch.find('if (pendingUpgrade.idleDetailCache &&')
cache_reuse_pos = dispatch.find('ScheduleCurrentNativeCacheHitIfAvailable()')
decode_pos = dispatch.find('QueueFullUpgrade(path, generation, maximumEdge, pendingUpgrade.idleDetailCache);')
assert idle_guard_pos >= 0 and cache_reuse_pos > idle_guard_pos and decode_pos > cache_reuse_pos
cache_hit_helper = section('bool ScheduleCurrentNativeCacheHitIfAvailable()', 'void PromoteSettledBrowsePreviewIfNeeded()')
assert 'QueueFullUpgrade' not in cache_hit_helper
assert 'QueueCurrentDecode' not in cache_hit_helper

# Ordinary Fit lookup must choose the retained ViewportReady quality slot before
# the generic/native CPU slot. Otherwise a resident Native can force a full-size
# upload even though the browse proxy and its GPU frame are already hot.
get_cached = section('std::shared_ptr<DecodedImage> GetCachedImage(', 'FileIdentityRecord StoreCachedImage(')
proxy_lookup_pos = get_cached.find('LookupInteractiveDisplayProxy')
generic_lookup_pos = get_cached.find('LookupCpuImage')
assert 'OrdinaryRasterViewportPolicy(path)' in get_cached
assert proxy_lookup_pos >= 0 and generic_lookup_pos > proxy_lookup_pos

# HEIC/HEIF/AVIF remain on their bounded foreground path until format-specific
# Direct-Native A/B evidence says otherwise. CMYK source provenance raises the
# decode-peak admission multiplier without making extension alone the policy.
settled_proxy = section('bool CurrentBrowseProxyNeedsSettledPromotion(', 'bool ScheduleCurrentNativeCacheHitIfAvailable()')
assert 'const bool specializedBoundedPath = boundedForeground;' in settled_proxy
assert 'HEIC/HEIF/AVIF' in settled_proxy
admission = section('bool NativeDecodeAdmissionAvailable(', 'bool PresentCachedCompareNative(')
assert 'image->sourceCmyk' in admission
assert '6ull' in admission
assert 'image->sourceCmyk = wicCmykSource;' in MAIN
assert 'draftImage->sourceCmyk = draftJpeg.cmyk;' in MAIN
assert 'fastImage->sourceCmyk = fastJpeg.cmyk;' in MAIN
assert 'QIEWER_BENCHMARK_DIRECT_NATIVE' in MAIN
assert 'QIEWER_BENCH_FORCE_DIRECT_NATIVE' in MAIN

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

# Compare viewport gestures may keep the bounded proxy as a fallback, but they
# must not demote an already-ready Native pane or cancel unrelated Native work.
compare_zoom = section('void ZoomCompare(', 'void ClearComparePanes()')
assert 'DemoteCompareDetailToInteractiveProxiesForGesture();' in compare_zoom
assert 'compareSession_.InteractiveProxyImage()' in MAIN
assert 'compareSession_.InteractiveProxyBitmap()' in MAIN
compare_cancel = section('void CancelCompareDetailUpgradesForInteraction()', 'void ToggleCompareFitAndActual(')
assert 'CancelCompareDetailUpgradeIo' not in compare_cancel
compare_demote = section('void DemoteCompareDetailToInteractiveProxiesForGesture()', 'void ZoomCompare(')
assert 'CommitPaneImage' not in compare_demote
assert 'PaneBitmap()' not in compare_demote

# Compare 100% owns the view transform. It may raise quality intent, but direct
# decode dispatch belongs to the independent sequential Native warm-up scheduler.
compare_toggle = section('void ToggleCompareFitAndActual(', 'void DemoteCompareDetailToInteractiveProxiesForGesture()')
assert 'ApplyFitActualView' in compare_toggle
assert 'MaybeUpgradeComparePane' not in compare_toggle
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
assert 'ArmViewportInteractionSettle(80u);' in MAIN
assert ('lostViewportPan' in MAIN or 'PointerInteractionOwner::ViewportPan' in MAIN)

print('PASS: viewport interaction keeps demand detail bounded and defers heavy upload')
