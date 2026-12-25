#!/usr/bin/env python3
"""Contract test for EXR thumbnail badge removal, provider version bump, and 2D open mode."""

from pathlib import Path
import sys
from contract_effective_sources import read_effective_installer

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
RASTER = (ROOT / 'tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp').read_text(encoding='utf-8')
VERSIONS = (ROOT / 'src/thumbnail_provider_versions.h').read_text(encoding='utf-8')
CMAKELIST = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
ISS = read_effective_installer(ROOT)
PS1 = (ROOT / 'installer/qiewer-cmyk-thumbnail.ps1').read_text(encoding='utf-8-sig')
MAIN = read_viewer_app_main_body(ROOT)

# 1. GIF, EXR and HDR must all route through the shared requested-label badge helper.
exr_block = RASTER[RASTER.index('case RasterKind::Exr:'):RASTER.index('case RasterKind::RadianceHdr:')]
assert 'RenderExrThumbnail(encoded, cx, bitmap)' in exr_block, "EXR thumbnail renderer missing"
assert 'RequestedRasterBadgeLabel' in RASTER, "requested raster badge routing is missing"
assert 'AddRequestedRasterBadge' in RASTER, "shared raster badge application is missing"
for label in ('GIF', 'EXR', 'HDR'):
    assert f'L"{label}"' in RASTER, f"{label} format badge must remain"

# 2. Version synchronization: provider 1.26.0 and cache revision 26.
assert 'kRasterProvider[] = L"1.27.0";' in VERSIONS, "kRasterProvider version is stale"
assert 'VERSION "${QIEWER_RASTER_PROVIDER_VERSION}"' in CMAKELIST, "CMake target VERSION for QiewerShellExtension not updated"
assert '#define CmykThumbnailProviderVersion "1.27.0"' in ISS, "Inno Setup CmykThumbnailProviderVersion not updated"
assert '#define CmykThumbnailCacheRevision "27"' in ISS, "Inno Setup CmykThumbnailCacheRevision not updated"
assert "[string]$ProviderVersion = ''" in PS1, "PowerShell script ProviderVersion not updated"
assert '[int]$CacheRevision = 0' in PS1, "PowerShell script CacheRevision not updated"

# 3. Main viewer: normal browsing is always flat 2D; automatic HDR360 switching is absent.
dispatch = MAIN[MAIN.index('void DispatchDeferredAdvancedPreviewBrowse'):MAIN.index('struct PdfGalleryItemLayout')]
assert 'Normal browsing is always flat 2D' in dispatch, "normal browse must remain flat 2D"
assert 'allowAutomaticHdr360' not in dispatch and 'EnterAdvancedPreviewHdrAuto' not in dispatch, "automatic HDR360 switching must be absent"
assert 'advancedPreviewHost_.RequestBrowse2D(' in dispatch and 'browseViewportWidth' in dispatch and 'browseViewportHeight' in dispatch, "deferred browse must route to viewport-bounded 2D browse mode"

# 4. Navigation first-frame contract: Deferred PreviewCore keeps the last
# complete presentation visible while the new HDR/EXR target prepares. Logical
# currentness changes immediately, so retained pixels are presentation-only and
# cannot become editable as the new file.
load_start = MAIN.index('void LoadCurrent(')
load_end = MAIN.index('void Navigate(int direction)', load_start)
load = MAIN[load_start:load_end]
boundary = load.index('const bool deferredPreviewOwnsPresentation =')
boundary_end = load.index(
    '// Ordinary host-raster browsing must not synchronously reset the',
    boundary)
deferred_branch = load.index(
    'if (!allowSequenceProxy && previewRoute.route == qiewer::integration::BrowseRoute::DeferredPreview2D)',
    boundary_end)
boundary_block = load[boundary:boundary_end]
assert 'action=retain-last-complete-frame' in boundary_block, "deferred PreviewCore must retain the previous complete frame"
assert 'currentImage_.reset();' not in boundary_block, "deferred PreviewCore must not blank the host image before first target frame"
assert 'ReleaseCurrentImagePresentation();' not in boundary_block, "deferred PreviewCore must not release the host bitmap before first target frame"
assert 'displayedSourceIdentityPath_.clear();' not in boundary_block, "stale frame identity must remain paired with retained pixels"
assert 'currentImageMatchesSource_ = false;' in boundary_block, "retained old pixels must be non-editable under the new logical target"
retarget_block = load[boundary_end:deferred_branch]
assert 'advancedPreviewHost_.OnCurrentFileChanged(' in retarget_block, "PreviewCore retarget call missing"
assert 'deferredPreviewOwnsPresentation || preserveRasterPreviewSurface' in retarget_block, "PreviewCore retarget must preserve the visible previous surface across either owner handoff"
assert 'QueueFastBrowseFeedback(path, generation, true)' in load[deferred_branch:], "deferred cold navigation must probe cheap first-frame sources"
assert boundary < boundary_end < deferred_branch, "first-frame retention must be established before deferred PreviewCore dispatch"

feedback_start = MAIN.index('// Ordinary discrete navigation remains cache/thumbnail-only')
feedback_end = MAIN.index('if (!cancelled() && fastElapsedMs >= 120u)', feedback_start)
feedback = MAIN[feedback_start:feedback_end]
assert 'deferredRadianceFirstFrame' not in feedback, "fast-feedback worker must not own a second HDR/PIC bounded decode"
assert 'previewcore2d-bounded-first-frame' not in feedback, "HDR first frame must be decoded only by PreviewCore"
assert 'deferredPreview2D ||' in feedback, "DeferredPreview2D must stay cache/thumbnail-only in fast-feedback worker"

ADV_CPP = (ROOT / 'src/advanced_preview_host.cpp').read_text(encoding='utf-8')
ADV_H = (ROOT / 'src/advanced_preview_host.h').read_text(encoding='utf-8')
assert 'ConstrainHdrBrowsePayloadToViewport' in ADV_CPP, "HDR/EXR Browse2D lacks a viewport proxy stage"
assert 'DEFERRED_2D_VIEWPORT_PROXY' in ADV_CPP, "viewport proxy diagnostics missing"
assert 'viewport_too_small' in ADV_CPP, "retained viewport proxy cannot reject an undersized resize cache hit"
assert 'sourceWidth' in ADV_H and 'sourceHeight' in ADV_H, "retained Browse2D record lacks source dimensions"
assert 'maxRetainedNonCurrent_ = 4' in ADV_H, "HDR/EXR retained owner must keep a +/-2 hot ring"
assert '192u * 1024u * 1024u' in ADV_H, "HDR/EXR retained owner fallback byte floor regressed"
assert '384u * 1024u * 1024u' in MAIN, "64 GiB-class HDR/EXR retained soft quota must allow the hot ring"

# Adjacent HDR/EXR/PIC must warm through PreviewCore's retained owner rather
# than a second generic decode worker. One staged neighbour is enough to make
# the common forward-navigation cold miss a retained CPU hit.
assert 'RequestBrowse2DStage' in ADV_H and 'RequestBrowse2DStage' in ADV_CPP, "PreviewCore neighbour staging API missing"
assert 'DEFERRED_2D_PREFETCH' in ADV_CPP, "PreviewCore neighbour staging diagnostics missing"
assert 'request.stageOnly' in ADV_CPP and 'StoreRetained2D(' in ADV_CPP, "staged Browse2D must populate the retained CPU cache"
assert 'advancedPreviewHost_.RequestBrowse2DStage(' in MAIN, "folder prefetch does not warm DeferredPreview2D neighbours"
assert 'HasExtension(candidate, {L".hdr", L".pic", L".exr"})' in MAIN, "PreviewCore neighbour warmup must stay scoped to HDR/EXR/PIC"
completion_start = MAIN.index('void HandleAdvancedPreviewCompletion')
completion_end = MAIN.index('ULONGLONG NavigationInputElapsedMs()', completion_start)
completion = MAIN[completion_start:completion_end]
assert 'SetTimer(hwnd_, kBrowseExpandedPrefetchTimerId, 16u, nullptr)' in completion, "PreviewCore viewport-ready commit must resume settled neighbour warmup"
assert 'Browse2DStageInFlight' in ADV_H and 'Browse2DStageInFlight' in ADV_CPP, "EXR exact-target stage handoff state missing"
assert 'event=handoff-preserved' in ADV_CPP, "EXR navigation must preserve an exact in-flight PreviewCore stage"
assert 'event=handoff-wait' in completion or 'event=handoff-wait' in MAIN, "foreground EXR dispatch must wait for the exact staged target"
assert 'event=handoff-complete' in completion, "staged EXR completion must resume foreground presentation"
assert 'CancelBrowse2DStage' in ADV_H and 'CancelBrowse2DStage' in ADV_CPP, "speculative PreviewCore stage cancellation seam missing"
assert 'event=cancel-for-raster' in ADV_CPP, "raster navigation cancellation diagnostic missing"
load_start = MAIN.index('void LoadCurrent(')
load_end = MAIN.index('void Navigate(int direction)', load_start)
load = MAIN[load_start:load_end]
assert 'advancedPreviewHost_.CancelBrowse2DStage();' in load, "normal raster navigation must cancel HDR/EXR/PIC speculative stage"

assert 'browseViewportReady = true' in ADV_H, "Browse2D completion cannot distinguish first-frame from viewport-ready"
assert 'DEFERRED_2D_FIRST_FRAME' in ADV_CPP, "Radiance HDR cold navigation lacks a real target first-frame stage"
assert 'DecodeBrowse2DBoundedFor' in ADV_CPP, "Radiance HDR first-frame must stay inside the PreviewCore decode ownership chain"
MODEL_BRIDGE = (ROOT / 'src/ipc/model_worker_preview_bridge.h').read_text(encoding='utf-8')
assert 'DecodeBrowse2DBoundedFor' in MODEL_BRIDGE, "Model-worker compatibility bridge must forward bounded Browse2D without changing ownership"
assert 'legacy_.DecodeBrowse2DBoundedFor' in MODEL_BRIDGE, "bounded Browse2D must stay in the in-process PreviewCore path"

assert 'kRadianceBrowseFirstFrameEdge = 720u' in ADV_CPP, "Radiance HDR first-frame edge contract regressed"
assert 'browseViewportReady = completion->browseViewportReady' in MAIN, "UI cannot distinguish bounded target first-frame from final viewport quality"
assert 'viewportReady=" +' in MAIN, "navigation first-present diagnostics must report bounded-vs-viewport quality"
assert 'bool presentImmediately = true' in ADV_H and 'if (presentImmediately)' in ADV_CPP, "ApplyCompletion must allow deferring the initial HDR Browse2D present"
assert 'bool forceRender = false' in ADV_H and 'if (forceRender || changed) Render();' in ADV_CPP, "PresentBrowse2DInRect must support forceRender for the deferred initial present"
assert 'deferHdrBrowse2DPresent' in completion, "HandleAdvancedPreviewCompletion must defer the initial HDR Browse2D present"
assert completion.index('displayedSourceIdentityPath_ = path;') < completion.index('if (IsPreviewCoreHdrPath(path))'), "displayedSourceIdentityPath_ must be updated before HDR view-lock and presentation-rect calculation"
assert 'advancedPreviewHost_.PresentBrowse2DInRect(CurrentBrowse2DPresentationRect(), true);' in completion, "HandleAdvancedPreviewCompletion must present HDR Browse2D with CurrentBrowse2DPresentationRect()"

LOADERS = (ROOT / 'external/QiewerAdvancedPreview/preview/src/asset_loaders.cpp').read_text(encoding='utf-8')
assert 'kExrCancelChunkRows = 256' in LOADERS, "OpenEXR reads are too small to use the configured internal thread pool effectively"
assert 'RgbeChannelToHalf' in LOADERS, "Radiance HDR hot loop regressed to per-pixel float exponent/half conversion"
assert 'SkipRadianceScanline' in LOADERS, "bounded Radiance decode must skip unsampled rows without expanding them"
bounded_radiance_start = LOADERS.index('static bool LoadRadianceHdrBounded')
bounded_radiance_end = LOADERS.index('bool LoadHdrImageBounded', bounded_radiance_start)
bounded_radiance = LOADERS[bounded_radiance_start:bounded_radiance_end]
assert 'if (oy<0)' in bounded_radiance and 'SkipRadianceScanline(' in bounded_radiance, "unsampled Radiance rows must use the compressed skip path"
radiance_start = LOADERS.index('static bool LoadRadianceHdr(')
radiance_end = LOADERS.index('static bool LoadRadianceHdrBounded', radiance_start)
assert 'XMConvertFloatToHalf' not in LOADERS[radiance_start:radiance_end], "Radiance full decode must use the RGBE-to-half lookup fast path"

print("PASS: EXR behavior contract (shared thumbnail badge, viewport proxy, retained hot ring, no-blank first-frame boundary)")
