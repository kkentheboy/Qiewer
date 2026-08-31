#!/usr/bin/env python3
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

dispatch_start = main.index('    void DispatchPendingFullUpgrade() {')
dispatch = main[dispatch_start:dispatch_start + 2400]
assert 'if (zoomAnimating_) return;' not in dispatch

handler = function_body('    void HandleAsyncImageReady(AsyncLoadResult* rawResult) {',
                        '    bool SignalUiTerminalMessage(')
assert 'deferredDetailUpgradeResult_ = std::move(result);' in handler
assert 'RequestZoomDetailForTarget(zoomTarget_);' in handler
assert 'lightweightBrowseBaseline' in handler
assert '(diskBaselineImage_ && diskBaselineImage_->displayProxy)' in handler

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
