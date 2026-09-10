#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
main = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')


def function_body(signature: str, next_signature: str) -> str:
    start = main.index(signature)
    end = main.index(next_signature, start + len(signature))
    return main[start:end]


# 1. Atomic Upgrade Replacement Contract
atomic = function_body('    bool CommitZoomDetailUpgradeAtomic(std::unique_ptr<AsyncLoadResult> result) {',
                       '    void HandleAsyncImageReady(AsyncLoadResult* rawResult) {')
assert 'CreateBitmapForImage(*result->image, &replacementBitmap)' in atomic
assert 'SafeRelease(bitmap_);' in atomic
assert 'bitmap_ = replacementBitmap;' in atomic
assert 'currentImage_ = result->image;' in atomic
assert 'resolutionRatio' in atomic
assert 'NotifyHighDetailPromoteReady();' in atomic

# 2. Async Handler decoupling
handler = function_body('    void HandleAsyncImageReady(AsyncLoadResult* rawResult) {',
                        '    bool SignalUiTerminalMessage(')
assert 'CommitZoomDetailUpgradeAtomic(std::move(result));' in handler
assert 'deferredDetailUpgradeResult_ = std::move(result);' in handler

# 3. 50 MP threshold and Preemption in RequestZoomDetailForTarget
policy = function_body('    void RequestZoomDetailForTarget(float targetZoom) {',
                       '    void CancelPendingFullUpgrade() {')
assert 'kUltraLargeImagePixelsThreshold' in policy
assert 'totalPixels > kUltraLargeImagePixelsThreshold' in policy
assert 'UpdateHighDetailButtonState();' in policy
assert 'if (isUltraLarge) UpdateHighDetailButtonState();' in policy
assert 'QueueFullUpgrade' in policy
assert not ('if (isUltraLarge) {' in policy and 'return;' in policy[policy.index('if (isUltraLarge) {'):policy.index('if (isUltraLarge) {') + 160])
assert 'imageLoad_.AdvanceUpgradeEpoch();' in policy
assert 'viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Upgrade);' in policy
assert 'CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());' in policy

# 4. Debounce and Demote hooks in Smooth Zoom
zoom = function_body('    void ArmZoomDetailDebounce(UINT delayMs = 70u) {',
                     '    void SetFitMode() {')
assert 'kZoomDetailDebounceTimerId' in zoom
assert 'kUltraLargeFitDemoteTimerId' in zoom
assert 'ArmZoomDetailDebounce(70u);' in zoom
assert 'RequestZoomDetailForTarget(actualZoom_);' in zoom
assert 'UpdateHighDetailButtonState();' in zoom

# 5. Fit demote & VRAM eviction
fit = function_body('    void SetFitMode() {', '    void SetActualSize() {')
assert 'KillTimer(hwnd_, kUltraLargeFitDemoteTimerId);' in fit
assert 'DemoteCurrentDetailToInteractiveProxyForGesture();' in fit

load_curr = function_body('    void LoadCurrent(bool deferRawNavigation = false) {',
                          '    void DispatchPendingRawNavigation() {')
assert 'KillTimer(hwnd_, kUltraLargeFitDemoteTimerId);' in load_curr
assert 'highDetailButtonState_ = HighDetailButtonState::Hidden;' in load_curr
assert 'prevPixels > kUltraLargeImagePixelsThreshold' in load_curr
assert 'SafeRelease(bitmap_);' in load_curr

# 6. Capsule HUD implementation
assert 'enum class HighDetailButtonState' in main
assert 'DrawHighDetailPromoteCapsule()' in main
assert 'TriggerHighDetailPromotion()' in main
assert 'HitTestHighDetailButton' in main

# 7. Progressive JPEG Draft & Parallel Color Conversion Contract
assert 'CommitProgressiveDraftAtomic' in main
assert 'HandleProgressiveDraftReady' in main
assert 'kMessageProgressiveDraftReady' in main
draft_commit = function_body('    bool CommitProgressiveDraftAtomic(',
                             '    void HandleProgressiveDraftReady(')
assert 'draft->progressiveDraft = true;' in draft_commit
assert 'draft->displayProxy = true;' in draft_commit
assert 'ResetViewForNewImage();' in draft_commit
assert 'bitmap_ = replacementBitmap;' in draft_commit

assert 'HRESULT ConvertColorContextParallel(' in main
assert 'fasticc::GlobalThreadPool().Submit(' in main
assert 'ConvertColorContextParallel(' in main

print('PASS large image streaming and tiering contract')

