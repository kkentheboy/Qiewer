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

# 3. >50 MP is automatic native detail, never a manual quality gate.
auto = function_body('    bool CurrentProxyNeedsAutomaticNativeUpgrade() const {',
                     '    bool CurrentBrowseProxyNeedsSettledPromotion(')
assert 'kUltraLargeImagePixelsThreshold' in auto
assert 'IsRawExtension(path)' in auto and 'IsPsdExtension(path)' in auto
settled = function_body('    void PromoteSettledBrowsePreviewIfNeeded() {',
                        '    void EndBrowseKeyHold(')
assert 'CurrentProxyNeedsAutomaticNativeUpgrade()' in settled
assert 'ArmCurrentFullUpgrade(250u, 0u);' in settled

policy = function_body('    void RequestZoomDetailForTarget(float targetZoom) {',
                       '    void CancelPendingFullUpgrade() {')
assert 'QueueFullUpgrade(zoomDetailUpgradePath_, zoomDetailUpgradeGeneration_, 0u);' in policy
assert 'requestFull ? 0u : requestedEdge' not in policy

# 4. Detail decode owns priority over speculative neighbours, but remains below foreground.
block = function_body('    void BlockSpeculativePrefetchForDetailUpgrade() {',
                      '    void ReleaseSpeculativePrefetchAfterDetailUpgrade(')
assert 'CancelSpeculativePrefetch();' in block
worker = function_body('    void StartUpgradeWorker() {', '    void RequestUpgradeWorkerStop() {')
assert 'THREAD_PRIORITY_BELOW_NORMAL' in worker
prefetch_start = function_body('    void StartPrefetchWorker() {', '    void RequestPrefetchWorkersStop() {')
assert 'detailUpgradeBlocksPrefetch_.load(std::memory_order_acquire)' in prefetch_start

# 5. Fit keeps already-decoded native raster detail. RAW remains the only gesture demotion exception.
fit = function_body('    void SetFitMode() {', '    void SetActualSize() {')
assert 'if (rawCurrent) DemoteCurrentDetailToInteractiveProxyForGesture();' in fit
assert 'SetTimer(hwnd_, kUltraLargeFitDemoteTimerId, 3000u, nullptr);' not in main

# 6. Legacy manual capsule routing is inert.
high_state = function_body('    void UpdateHighDetailButtonState() {',
                           '    void NotifyHighDetailPromoteReady() {')
assert 'HighDetailButtonState::Hidden' in high_state
assert 'HighDetailButtonState::Visible' not in high_state
hit = function_body('    bool HitTestHighDetailButton(', '    void TriggerHighDetailPromotion() {')
assert 'return false;' in hit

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

