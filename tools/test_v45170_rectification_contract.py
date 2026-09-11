#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8-sig")
RAW = (ROOT / "src/raw_worker.cpp").read_text(encoding="utf-8-sig")
ADV = (ROOT / "src/advanced_preview_host.cpp").read_text(encoding="utf-8-sig")
ASSOC = (ROOT / "installer/qiewer-associations.ps1").read_text(encoding="utf-8-sig")
INSTALLER = (ROOT / "installer/Qiewer_core.iss").read_text(encoding="utf-8-sig")
RELEASE = (ROOT / "build_release_core.bat").read_text(encoding="utf-8-sig")
VSCODE = (ROOT / "tools/vscode_build.bat").read_text(encoding="utf-8-sig")
CMAKE = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8-sig")


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    assert start >= 0, f"missing {signature}"
    brace = source.find("{", start)
    assert brace >= 0
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == "{": depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0: return source[start:i + 1]
    raise AssertionError(f"unterminated {signature}")

# Version and persistent realtime worker are part of every formal release/package path.
version_match = re.search(r'set\(QIEWER_VERSION\s+\"([0-9]+\.[0-9]+\.[0-9]+)\"\)', CMAKE)
assert version_match, "QIEWER_VERSION missing"
assert version_match.group(1) >= "4.5.170"
assert "QiewerModelWorker" in CMAKE
for text in (INSTALLER, RELEASE, VSCODE):
    assert "QiewerModelWorker.exe" in text
assert 'QIEWER_DEFER_MODEL_3D_SOAK' in RELEASE
assert '-Mode Soak -BuildDir build' in RELEASE

# Later upgrades may reconstruct the Qiewer-owned association set from desired + backup
# state. The whole-hive walks remain only as a migration fallback when no marker exists.
extset = function_body(ASSOC, "function Get-ReconcileExtensionSet")
assert "Test-ReconcileStateMarkerPresent" in extset
assert extset.index("Test-ReconcileStateMarkerPresent") < extset.index("$userChoiceRoot")
assert r"HKCU:\Software\Classes" in extset
marker = function_body(ASSOC, "function Test-ReconcileStateMarkerPresent")
assert "Test-QiewerProgId $progId" in marker
assert "IndexOf('=')" in marker

# >50MP proxies continue automatically to native/source pixels without a manual gate.
auto = function_body(MAIN, "bool CurrentProxyNeedsAutomaticNativeUpgrade() const")
assert "kUltraLargeImagePixelsThreshold" in auto
zoom = function_body(MAIN, "void RequestZoomDetailForTarget(float targetZoom)")
assert "QueueFullUpgrade(zoomDetailUpgradePath_, zoomDetailUpgradeGeneration_, 0u);" in zoom

# Three-channel/LinearRaw DNGs retain valid R/G/B camera WB and substitute G1 for G2.
# 4.5.172+ moved this policy into the shared RAW WB authority instead of duplicating it here.
assert '#include "raw_white_balance.h"' in RAW
assert "NormalizeCameraWhiteBalance(multipliers)" in RAW
wb = (ROOT / "src/raw_white_balance.h").read_text(encoding="utf-8-sig")
assert "multipliers[3] = multipliers[1]" in wb
assert "channel < 3" in wb or "for (std::size_t channel = 0; channel < 3" in wb

# PSD CMYK uses the same safe default profile family before arithmetic fallback.
psd_start = MAIN.index("HRESULT DecodePsdComposite(")
psd_end = MAIN.index("bool ExtractPsdThumbnailJpeg", psd_start)
psd = MAIN[psd_start:psd_end]
profile_at = psd.index("SafeDefaultCmykProfile")
arithmetic_at = psd.index("255u - std::min<UINT>(255u, c + k)")
assert profile_at < arithmetic_at
assert "if (colorMode == 4u)" in psd
assert "if (srgbPixels.empty())" in psd
assert "if (shouldCancel && shouldCancel())" in psd
assert "(y & 31u)" not in psd

# Region/occlusion changes on the DXGI child are followed by a fresh Present; unchanged
# geometry is a no-op so toolbar animation does not create a render storm.
occlusion = function_body(ADV, "void AdvancedPreviewHost::SetParentOverlayOcclusions(")
assert "if (!changed) return;" in occlusion
assert "ApplyParentOverlayOcclusion();" in occlusion
assert "bridge_.Render();" in occlusion

# Automatic HDR/model routing must preserve an already-hidden/startup-hidden toolbar.
# Explicit user entry and first real model interaction still reveal native controls.
auto_hdr = function_body(MAIN, "void DispatchDeferredAdvancedPreviewBrowse(bool allowAutomaticHdr360")
assert "advancedPreviewHdrAutoPending_ = true" in auto_hdr
assert "RevealToolbarForAdvancedPreview();" not in auto_hdr
load_current = function_body(MAIN, "void LoadCurrent(bool deferRawNavigation")
model_block = load_current[load_current.index("BrowseRoute::ModelPlaceholder"):load_current.index("FileIdentityRecord cachedIdentity")]
assert "RevealToolbarForAdvancedPreview();" not in model_block
assert "ActivateModelRealtimeFromInteraction(std::nullopt, 0.0f, false)" in model_block
explicit_entry = function_body(MAIN, "void EnterAdvancedPreview()")
assert "RevealToolbarForAdvancedPreview();" in explicit_entry
model_interaction = function_body(MAIN, "bool ActivateModelRealtimeFromInteraction(")
assert "bool revealToolbar = true" in model_interaction
assert "if (revealToolbar) RevealToolbarForAdvancedPreview();" in model_interaction
assert "advancedPreviewToolbarHeldHidden_" in MAIN

# Taskbar restore is lifecycle, not a toolbar reveal gesture.
assert "toolbarHiddenBeforeMinimize_" in MAIN
assert "toolbarRestoreActivationPending_" in MAIN
assert "returningFromTaskbarRestore && toolbarHiddenBeforeMinimize_" in MAIN
assert ("restoring && toolbarHiddenBeforeMinimize_" in MAIN or
        "restoring && settings_.toolbarAutoHideEnabled && toolbarHiddenBeforeMinimize_" in MAIN)

# 4.5.178 replaces the old leave-RAW demotion with an atomic presentation hand-off.
# Old pixels are detached from the target source immediately, but remain visually
# intact until the target frame commits; this prevents held-key shrink/black flashes.
navigate = function_body(MAIN, "void Navigate(int direction)")
assert "DemoteCurrentDetailToInteractiveProxyForGesture();" not in navigate
navigate_to = function_body(MAIN, "void NavigateTo(size_t index)")
assert "DemoteCurrentDetailToInteractiveProxyForGesture();" not in navigate_to
load_current = function_body(MAIN, "void LoadCurrent(bool deferRawNavigation")
assert "Navigation is an atomic presentation hand-off" in load_current
assert "currentImageMatchesSource_ = false;" in load_current

# Rapid navigation accelerates (235 -> 120ms range), keeps a moving band, and freezes
# shortly after the repeat burst stops instead of expanding to a nearly static full pill.
band = function_body(MAIN, "void DrawNavigationMetadataBand(")
assert "0.26f + 0.30f * expansion" in band
assert "235.0f - 115.0f * EaseOutCubic(acceleration)" in band
assert "age > 90u" in band
assert "kBurstTravelMs = 330.0f" not in band
assert "boxCenter - movingCenter" not in band

print("PASS: Qiewer 4.5.170+ real-machine rectification static contract")
