from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / 'src/main.cpp'
TEST = ROOT / 'tools/test_zoom_detail_upgrade_contract.py'
text = MAIN.read_text(encoding='utf-8-sig')
original = text


def replace_once(old: str, new: str, label: str) -> None:
    global text
    count = text.count(old)
    if count != 1:
        raise SystemExit(f'{label}: expected one exact match, got {count}')
    text = text.replace(old, new, 1)


# 1) Wheel zoom must no longer throw away a high-detail/full raster or cancel a
# useful detail request on every notch. Detail demand is evaluated after the new
# zoom target is known.
replace_once(
'''    void StartSmoothZoom(short wheelDelta, POINT anchorScreen) {
        if (!currentImage_ || !bitmap_ || wheelDelta == 0) return;
        DemoteCurrentDetailToInteractiveProxyForGesture();
        HideToolbarForViewportTransform();
        zoomEaseInOut_ = false;
        imageLoad_.ClearRawActualSizeUpgrade();
        // Every wheel event owns the interaction immediately. Any outstanding
        // detail decode (including an explicit request that has not yet committed)
        // is cancelled before changing the transform. Wheel zoom itself never
        // launches a new raster decode; it only scales the already-uploaded proxy.
        // This keeps continuous in/out gestures independent of JPEG size.
        CancelPendingFullUpgrade();
''',
'''    void StartSmoothZoom(short wheelDelta, POINT anchorScreen) {
        if (!currentImage_ || !bitmap_ || wheelDelta == 0) return;
        HideToolbarForViewportTransform();
        zoomEaseInOut_ = false;
        imageLoad_.ClearRawActualSizeUpgrade();
        // Wheel input owns only the transform. Keep an already-sharp raster and
        // keep a useful detail decode alive while the user continues scrolling;
        // cancelling/demoting on every notch is exactly what made zoom outrun
        // image quality. Navigation/Fit still cancel detail work explicitly.
''',
'StartSmoothZoom cancellation/demotion')

replace_once(
'''        zoomTarget_ = std::clamp(base * factor, 0.01f, 64.0f);
        zoomAnchorImage_ = anchorImage;
''',
'''        zoomTarget_ = std::clamp(base * factor, 0.01f, 64.0f);
        RequestZoomDetailForTarget(zoomTarget_);
        zoomAnchorImage_ = anchorImage;
''',
'zoom demand hook')

# 2) Add demand policy and deferred-commit helper immediately before the existing
# full-upgrade cancellation seam. Existing maximumEdge decode remains Authority;
# this only decides when/how much detail to ask from it.
marker = '''    void CancelPendingFullUpgrade() {
'''
if text.count(marker) != 1:
    raise SystemExit(f'upgrade seam: expected one marker, got {text.count(marker)}')
helpers = r'''    void ResetZoomDetailUpgradeState() {
        zoomDetailUpgradeInFlight_ = false;
        zoomDetailUpgradeGeneration_ = 0u;
        zoomDetailUpgradePath_.clear();
        deferredDetailUpgradeResult_.reset();
    }

    void CommitDeferredDetailUpgradeIfIdle() {
        if (!deferredDetailUpgradeResult_ || windowMinimized_ || zoomAnimating_ || panning_ ||
            imageCache_.IsViewportPrefetchPaused()) return;
        std::unique_ptr<AsyncLoadResult> deferred = std::move(deferredDetailUpgradeResult_);
        HandleAsyncImageReady(deferred.release());
    }

    void RequestZoomDetailForTarget(float targetZoom) {
        if (workspaceMode_ != WorkspaceMode::Normal || pdfRuntime_.DocumentActive() || SequenceActive() ||
            IsCompareVisualMode() || navigationState_.fast || !currentImage_ || !currentImageMatchesSource_ ||
            !currentImage_->displayProxy || files_.empty() || currentIndex_ >= files_.size()) return;
        const UINT decodedEdge = std::max(currentImage_->width, currentImage_->height);
        const auto outputDimensions = ResolveDisplayedOutputDimensions();
        const UINT sourceEdge = std::max(outputDimensions.first, outputDimensions.second);
        if (decodedEdge == 0u || sourceEdge <= decodedEdge) return;

        // Trigger before a proxy reaches visible 1:1 so detail normally arrives
        // before softness becomes obvious. 25% headroom prevents rebuilding for
        // every small wheel notch; 1.65x is the minimum useful quality jump.
        const float visibleDemand = static_cast<float>(decodedEdge) * std::max(0.01f, targetZoom);
        if (visibleDemand < static_cast<float>(decodedEdge) * 0.82f) return;
        if (zoomDetailUpgradeInFlight_ && zoomDetailUpgradeGeneration_ == imageLoad_.CurrentGeneration() &&
            SamePath(zoomDetailUpgradePath_, files_[currentIndex_])) return;

        const double demandWithHeadroom = std::ceil(static_cast<double>(visibleDemand) * 1.25);
        const double growthTarget = std::ceil(static_cast<double>(decodedEdge) * 1.65);
        UINT requestedEdge = static_cast<UINT>(std::min<double>(
            static_cast<double>(sourceEdge), std::max(demandWithHeadroom, growthTarget)));
        const bool requestFull = static_cast<double>(requestedEdge) >=
            static_cast<double>(sourceEdge) * 0.85;
        if (!requestFull && requestedEdge <= decodedEdge) return;
        if (!EnsureUpgradeWorkerStarted()) return;

        zoomDetailUpgradeInFlight_ = true;
        zoomDetailUpgradeGeneration_ = imageLoad_.CurrentGeneration();
        zoomDetailUpgradePath_ = files_[currentIndex_];
        // Decode starts immediately on the existing background upgrade worker.
        // GPU replacement is separately deferred until the interaction is idle.
        QueueFullUpgrade(zoomDetailUpgradePath_, zoomDetailUpgradeGeneration_,
            requestFull ? 0u : requestedEdge);
    }

'''
text = text.replace(marker, helpers + marker, 1)

# Cancellation belongs to actual source/view changes, not each wheel notch. It must
# also discard any decoded-but-not-yet-uploaded replacement for that old intent.
replace_once(
'''    void CancelPendingFullUpgrade() {
        KillTimer(hwnd_, kIdleFullUpgradeTimerId);
        imageLoad_.ClearPendingFullUpgrade();
''',
'''    void CancelPendingFullUpgrade() {
        KillTimer(hwnd_, kIdleFullUpgradeTimerId);
        imageLoad_.ClearPendingFullUpgrade();
        ResetZoomDetailUpgradeState();
''',
'cancel detail state')

# 3) Decoding is allowed while zoom animation is running. The UI upload is the
# expensive part and is deferred below, so blocking dispatch here only delays quality.
old_dispatch = '''    void DispatchPendingFullUpgrade() {
        // Smooth zoom already owns a refresh-rate-aware ticker. Do not add a
        // second 60 Hz WM_TIMER loop that can starve input/paint while doing no
        // useful upgrade work. The pending request stays intact and every zoom
        // completion path dispatches it exactly once.
        if (zoomAnimating_) return;
        KillTimer(hwnd_, kIdleFullUpgradeTimerId);
'''
new_dispatch = '''    void DispatchPendingFullUpgrade() {
        // Detail decode is background work and may overlap a smooth zoom. Only the
        // D2D replacement upload is deferred until interaction settles, so there is
        // no reason to strand source-resolution IO behind the animation ticker.
        KillTimer(hwnd_, kIdleFullUpgradeTimerId);
'''
replace_once(old_dispatch, new_dispatch, 'dispatch during zoom')

# 4) A valid background result must not be thrown away merely because the user is
# still scrolling/panning. Retain the newest result and commit it after settle.
old_busy = '''                if (windowMinimized_ || zoomAnimating_ || panning_ || imageCache_.IsViewportPrefetchPaused()) {
                    // The current interaction owns responsiveness. Even a valid
                    // decode result is discarded rather than performing a large
                    // UI-thread texture upload in the middle of a gesture/resize.
                    return;
                }
'''
new_busy = '''                if (windowMinimized_ || zoomAnimating_ || panning_ || imageCache_.IsViewportPrefetchPaused()) {
                    // Keep interaction latency independent of large texture uploads,
                    // but do not throw away useful decoded detail. The newest valid
                    // result is committed once zoom/pan settles.
                    deferredDetailUpgradeResult_ = std::move(result);
                    return;
                }
                const bool zoomDemandResult = zoomDetailUpgradeInFlight_ &&
                    result->generation == zoomDetailUpgradeGeneration_ &&
                    !zoomDetailUpgradePath_.empty() && SamePath(result->path, zoomDetailUpgradePath_);
                if (zoomDemandResult) {
                    zoomDetailUpgradeInFlight_ = false;
                    zoomDetailUpgradeGeneration_ = 0u;
                    zoomDetailUpgradePath_.clear();
                }
'''
replace_once(old_busy, new_busy, 'defer detail commit')

# After a bounded quality replacement, immediately re-evaluate the user's current
# target. This gives 1.65x-ish progressive steps and naturally ends in maximumEdge=0.
old_proxy_return = '''                        DisplayLoadedImage(result->image, &result->identity);
                    }
                    UpdateTitle();
                    UpdateToolbarState();
                    InvalidateImageViewport();
                    return;
'''
new_proxy_return = '''                        DisplayLoadedImage(result->image, &result->identity);
                        RequestZoomDetailForTarget(zoomTarget_);
                    }
                    UpdateTitle();
                    UpdateToolbarState();
                    InvalidateImageViewport();
                    return;
'''
# This exact block is intentionally specific to background-upgrade proxy handling.
if text.count(old_proxy_return) < 1:
    raise SystemExit('bounded proxy upgrade return block not found')
text = text.replace(old_proxy_return, new_proxy_return, 1)

# A full replacement has finished the zoom-demand request. Re-evaluation is a no-op
# once displayProxy=false but keeps the state transition explicit.
old_detail_ready = '''                fasticc::AppendDiagnosticLog(L"UPGRADE", L"detail ready generation=" +
                    std::to_wstring(result->generation) + L" path=" + result->path);
                return;
'''
new_detail_ready = '''                RequestZoomDetailForTarget(zoomTarget_);
                fasticc::AppendDiagnosticLog(L"UPGRADE", L"detail ready generation=" +
                    std::to_wstring(result->generation) + L" path=" + result->path);
                return;
'''
replace_once(old_detail_ready, new_detail_ready, 'full detail completion')

# If a zoom-demand decode failed, do not leave the in-flight guard stuck forever.
old_upgrade_failure = '''            if (result->backgroundUpgrade) {
                if (rawActualSizeRequest) {
                    imageLoad_.ClearRawActualSizeUpgrade();
                }
                loadStatusOverlayText_.clear();
'''
new_upgrade_failure = '''            if (result->backgroundUpgrade) {
                if (zoomDetailUpgradeInFlight_ && result->generation == zoomDetailUpgradeGeneration_ &&
                    !zoomDetailUpgradePath_.empty() && SamePath(result->path, zoomDetailUpgradePath_)) {
                    zoomDetailUpgradeInFlight_ = false;
                    zoomDetailUpgradeGeneration_ = 0u;
                    zoomDetailUpgradePath_.clear();
                }
                if (rawActualSizeRequest) {
                    imageLoad_.ClearRawActualSizeUpgrade();
                }
                loadStatusOverlayText_.clear();
'''
replace_once(old_upgrade_failure, new_upgrade_failure, 'failed detail guard reset')

# 5) The existing viewport-settle seam is shared by wheel and pan, so commit the
# retained replacement there before speculative prefetch resumes consuming IO.
replace_once(
'''        imageCache_.SetViewportPrefetchPaused(false);
        if (shuttingDown_.load() || windowMinimized_ || navigationState_.fast ||
''',
'''        imageCache_.SetViewportPrefetchPaused(false);
        CommitDeferredDetailUpgradeIfIdle();
        if (shuttingDown_.load() || windowMinimized_ || navigationState_.fast ||
''',
'deferred detail settle commit')

# 6) Update comments that encoded the old "wheel never upgrades" product rule.
replace_once(
'''                // Keep the foreground proxy as the stable browsing/zoom surface.
                // Do not automatically promote ordinary camera rasters after first
                // paint or after fast browsing: those hidden decodes were able to
                // collide with a later wheel gesture. Explicit 100%/actual-size is
                // the only normal-view path that asks for source-resolution pixels.
''',
'''                // Keep the foreground proxy as the fast first-paint surface.
                // Detail promotion is demand-driven by zoom: it starts only when
                // visible pixels approach this proxy's native resolution.
''',
'foreground proxy comment')
replace_once(
'''        // Editable WIC rasters get a canvas-sized foreground proxy first. Source
        // resolution is requested only by explicit 100%/actual-size actions;
        // ordinary browsing, wheel zoom and resize stay on this bounded proxy.
''',
'''        // Editable WIC rasters get a canvas-sized foreground proxy first. Wheel
        // zoom later promotes detail only when the visible pixel demand requires it;
        // ordinary Fit/browsing stays on this bounded first-paint surface.
''',
'foreground preview policy comment')

# 7) Member state stays local to the existing normal-view zoom authority.
replace_once(
'''    float actualZoom_ = 1.0f;
    float zoomTarget_ = 1.0f;
    float panX_ = 0.0f;
''',
'''    float actualZoom_ = 1.0f;
    float zoomTarget_ = 1.0f;
    bool zoomDetailUpgradeInFlight_ = false;
    uint64_t zoomDetailUpgradeGeneration_ = 0u;
    std::wstring zoomDetailUpgradePath_;
    std::unique_ptr<AsyncLoadResult> deferredDetailUpgradeResult_;
    float panX_ = 0.0f;
''',
'zoom detail member state')

if text == original:
    raise SystemExit('main.cpp did not change')
MAIN.write_text(text, encoding='utf-8-sig')

TEST.write_text(r'''#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
main = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')


def function_body(signature: str, next_signature: str) -> str:
    start = main.index(signature)
    end = main.index(next_signature, start + len(signature))
    return main[start:end]

zoom = function_body('    void StartSmoothZoom(short wheelDelta, POINT anchorScreen) {',
                     '    void FinishSmoothZoomImmediately() {')
assert 'RequestZoomDetailForTarget(zoomTarget_);' in zoom
assert 'DemoteCurrentDetailToInteractiveProxyForGesture();' not in zoom
assert 'CancelPendingFullUpgrade();' not in zoom

policy = function_body('    void RequestZoomDetailForTarget(float targetZoom) {',
                       '    void CancelPendingFullUpgrade() {')
for token in ('0.82f', '1.25', '1.65', '0.85', 'QueueFullUpgrade(', 'requestFull ? 0u : requestedEdge'):
    assert token in policy, token
assert 'workspaceMode_ != WorkspaceMode::Normal' in policy
assert 'pdfRuntime_.DocumentActive()' in policy
assert 'zoomDetailUpgradeInFlight_' in policy

dispatch = function_body('    void DispatchPendingFullUpgrade() {',
                         '    D2D1_POINT_2F ScreenToImagePointForZoom(')
assert 'if (zoomAnimating_) return;' not in dispatch

handler = function_body('    void HandleAsyncImageReady(AsyncLoadResult* rawResult) {',
                        '    bool SignalUiTerminalMessage(')
assert 'deferredDetailUpgradeResult_ = std::move(result);' in handler
assert 'RequestZoomDetailForTarget(zoomTarget_);' in handler

resume = function_body('    void ResumeSpeculativePrefetchAfterViewportInteraction() {',
                       '    void ArmViewportInteractionSettle(')
assert 'CommitDeferredDetailUpgradeIfIdle();' in resume

cancel = function_body('    void CancelPendingFullUpgrade() {',
                       '    void ArmCurrentFullUpgrade(')
assert 'ResetZoomDetailUpgradeState();' in cancel

# Explicit Fit remains a valid memory-release boundary; wheel zoom is not.
fit = function_body('    void SetFitMode() {', '    void SetActualSize() {')
assert 'DemoteCurrentDetailToInteractiveProxyForGesture();' in fit

print('PASS wheel zoom demand-detail upgrade contract')
''', encoding='utf-8')

print('PATCH_OK main.cpp + zoom detail contract')
