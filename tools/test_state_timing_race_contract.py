from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")

checks = {
    "browse window has one source of truth": (
        "constexpr UINT kBrowseBurstWindowMs = 300;" in MAIN
        and "constexpr UINT kBrowseSettleDelayMs = 340;" in MAIN
        and "navigationNow, kBrowseBurstWindowMs" in MAIN
        and "ArmBrowseSettleTimer(kBrowseSettleDelayMs);" in MAIN
    ),
    "browse settle timer has synchronous fallback": (
        "bool ArmBrowseSettleTimer(UINT delayMs)" in MAIN
        and "SetTimer(hwnd_, kBrowseSettleTimerId, delayMs, nullptr) != 0u" in MAIN
        and "navigationState_.burstCount = 0;" in MAIN
    ),
    "folder refresh worker-start failure clears busy state": (
        "if (!EnsureFolderScanWorkerStarted())" in MAIN
        and "if (refresh) {" in MAIN
        and "folderBrowse_.SetFolderRefreshInProgress(false);" in MAIN
        and "loadStatusOverlayText_.clear();" in MAIN
    ),
    "navigation has no competing RAW debounce authority": (
        "kRawNavigationDebounceTimerId" not in MAIN
        and "DispatchPendingRawNavigation" not in MAIN
        and "PendingRawNavigation" not in MAIN
    ),
    "ocr workspace presents progress and result without deferred veil state": (
        "bool StartOcrWorkspace(" in MAIN
        and "ocrOverlay_.BeginWorkspace(" in MAIN
        and "void PresentOcrResult(" in MAIN
        and "ocrOverlay_.ShowResult(content)" in MAIN
        and "ocrDeferredResultText_" not in MAIN
        and "ocrVeilFadeActive_" not in MAIN
    ),
    "edge compare shares the single UI motion wake source": (
        "edgeComparePreviewAnimating_ || edgeCompareCommitFadeActive_" in MAIN
        and "if (edgeComparePreviewAnimating_ || edgeCompareCommitFadeActive_) AdvanceEdgeCompareAnimations();" in MAIN
        and "kEdgeComparePreviewTimerId" not in MAIN
        and "edgeComparePreviewTicker_" not in MAIN
    ),
    "temporary group animation shares the single UI motion wake source": (
        "temporaryGroupAnimationActive_ || temporaryGroupGapAnimationActive_" in MAIN
        and "if (temporaryGroupAnimationActive_) AdvanceTemporaryGroupAnimation();" in MAIN
        and "kTemporaryGroupAnimationTimerId" not in MAIN
        and "temporaryGroupAnimationTicker_" not in MAIN
    ),
    "minimize clears unresumable zoom state": (
        "zoomTarget_ = actualZoom_;" in MAIN
        and "zoomAnimating_ = false;" in MAIN
        and "StopSmoothZoomTicker();" in MAIN
    ),
    "zoom completion releases only explicit pending full upgrade": (
        "void FinishSmoothZoomImmediately()" in MAIN
        and "if (imageLoad_.HasPendingFullUpgrade()) DispatchPendingFullUpgrade();" in MAIN
        and "void StartSmoothZoom(" in MAIN
        and "CancelPendingFullUpgrade();" in MAIN
        and "ArmCurrentFullUpgrade" not in MAIN[
            MAIN.find("void StartSmoothZoom("):MAIN.find("void FinishSmoothZoomImmediately(")
        ]
    ),
    "full upgrade timer has fallback": (
        "SetTimer(hwnd_, kIdleFullUpgradeTimerId, std::max<UINT>(250u, delayMs), nullptr) == 0u" in MAIN
        and "DispatchPendingFullUpgrade();" in MAIN
    ),
    "sequence fallback timer reports real state": (
        "sequenceTimerRunning_ = SetTimer(hwnd_, kFallbackSequenceTimerId, interval, nullptr) != 0u;" in MAIN
        and "usingFallbackSequenceTimer_ = sequenceTimerRunning_;" in MAIN
    ),
}

failed = [name for name, ok in checks.items() if not ok]
if failed:
    for name in failed:
        print(f"FAIL: {name}")
    raise SystemExit(1)
for name in checks:
    print(f"PASS: {name}")
print("STATE/TIMING RACE CONTRACT PASS")
