#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
read = lambda rel: (ROOT / rel).read_text(encoding="utf-8-sig")

main = read("src/main.cpp")
image_decode = read("src/image_decode.h")
raw_worker = read("src/raw_worker.cpp")
raw_core = read("src/raw_core/raw_core.cpp")
raw_core_h = read("src/raw_core/raw_core.h")
raw_adapter = read("src/raw_core/raw_core_libraw_adapter.cpp")
wb = read("src/raw_white_balance.h")
orientation = read("src/raw_orientation.h")
cmake = read("CMakeLists.txt")
version_iss = read("version.iss")
readme = read("README.md")
manifest = read("resources/app.manifest")
app_rc = read("resources/app.rc")
revision = read("SOURCE_REVISION.txt")
packer = read("pack_source.py")
provenance = read("tools/RESTORE_V13_PROVENANCE.txt")
stage_restore = read("tools/stage_restore_sdk_runtime.ps1")
windows_acceptance = read("docs/WINDOWS_REAL_ACCEPTANCE.md")
bootstrap_core = read("tools/bootstrap_core_archives.ps1")
bootstrap_deps = read("tools/bootstrap_deps.ps1")
pdfium_setup = read("tools/setup_pdfium_runtime.ps1")
preview_prepare = read("external/QiewerAdvancedPreview/tools/prepare_deps.ps1")
release_bat = read("build_release.bat")

def function_body(source: str, signature: str) -> str:
    start = source.index(signature)
    paren_depth = 0
    saw_paren = False
    brace = None
    for i in range(start, len(source)):
        c = source[i]
        if c == "(":
            paren_depth += 1
            saw_paren = True
        elif c == ")" and saw_paren:
            paren_depth -= 1
        elif c == "{" and saw_paren and paren_depth == 0:
            brace = i
            break
    if brace is None:
        raise AssertionError(f"function body missing: {signature}")
    depth = 0
    for i in range(brace, len(source)):
        c = source[i]
        if c == "{": depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return source[start:i + 1]
    raise AssertionError(f"unterminated function: {signature}")

# One product version authority across the exact Candidate.
match = re.search(r'#define\s+QiewerVersion\s+"([0-9]+\.[0-9]+\.[0-9]+)"', version_iss)
assert match, "version.iss product version missing"
version = match.group(1)
assert tuple(map(int, version.split("."))) >= (4, 5, 176), f"unexpected rectification version {version}"
assert f"current source version is **{version}**" in readme
assert f"Qiewer {version}" in windows_acceptance and f"{version} Candidate" in windows_acceptance
assert f'set(QIEWER_VERSION "{version}")' in cmake
assert f'QIEWER_VERSION={version}' in revision
assert f'version="{version}.0"' in manifest
major, minor, patch = version.split(".")
assert f"FILEVERSION {major},{minor},{patch},0" in app_rc
assert f"PRODUCTVERSION {major},{minor},{patch},0" in app_rc
assert 'root / "SOURCE_REVISION.txt"' in packer and 'changed.append("SOURCE_REVISION.txt")' in packer
assert '"_package_metadata"' in packer, "repacking must exclude stale archive metadata"
assert not (ROOT / "_PACKAGE_METADATA").exists(), "stale input package metadata must not remain in exact Candidate"

# Foreground presentation is prepared before logical/GPU state is committed.
display = function_body(main, "void DisplayLoadedImage(")
assert "AcquireNormalGpuBitmap(" in display
assert "CreateBitmapForImage(*image, &preparedBitmap)" in display
commit_at = display.index("currentImage_ = image;")
assert display.index("AcquireNormalGpuBitmap(") < commit_at
assert display.index("CreateBitmapForImage(*image, &preparedBitmap)") < commit_at
assert "currentImageMatchesSource_ = previousMatchesSource &&" in display
assert "SamePath(previousDisplayedPath, displayedPath)" in display
assert "navigationAwaitingNewFrame_ = false;" in display
assert "PRESENT" in display

cooperative = function_body(main, "void StepCooperativeForegroundPresentation()")
assert "ID2D1Bitmap* replacement = nullptr;" in cooperative
assert "CreateBitmapForImage(*fallbackImage, &replacement)" in cooperative
assert cooperative.index("CreateBitmapForImage(*fallbackImage, &replacement)") < cooperative.index("currentImage_ = fallbackImage;")
assert "currentImageMatchesSource_ = true;" in cooperative

# Window lifecycle cannot manufacture toolbar reveal intent.
activate_start = main.index("case WM_ACTIVATE:")
activate_end = main.index("case WM_", activate_start + len("case WM_ACTIVATE:"))
activate = main[activate_start:activate_end]
for token in (
    "toolbarHiddenBeforeExternalDeactivate_",
    "toolbarRestoreActivationPending_",
    "toolbarHiddenBeforeMinimize_",
    "SetToolbarAutoHideStateImmediate(true, false)",
    "SetToolbarAutoHideStateImmediate(false, false)",
):
    assert token in activate, f"toolbar lifecycle token missing: {token}"
assert "SetToolbarAutoHideTarget(false" not in activate, "WM_ACTIVATE must not create reveal animation"
assert "Activation/restore/shell foregrounding are lifecycle events" in activate

# 4.5.177 retires the >50 MP manual gate: settled large rasters go straight
# from a first-paint proxy to native/source pixels on the upgrade worker.
high_state = function_body(main, "void UpdateHighDetailButtonState()")
assert "HighDetailButtonState::Hidden" in high_state
assert "HighDetailButtonState::Visible" not in high_state
promote_policy = function_body(main, "bool CurrentProxyNeedsAutomaticNativeUpgrade() const")
assert "kUltraLargeImagePixelsThreshold" in promote_policy
assert "IsRawExtension(path)" in promote_policy and "IsPsdExtension(path)" in promote_policy
settled = function_body(main, "void PromoteSettledBrowsePreviewIfNeeded()")
assert "CurrentProxyNeedsAutomaticNativeUpgrade()" in settled
assert "ArmCurrentFullUpgrade(250u, 0u);" in settled
zoom = function_body(main, "void RequestZoomDetailForTarget(float targetZoom)")
assert "QueueFullUpgrade(zoomDetailUpgradePath_, zoomDetailUpgradeGeneration_, 0u);" in zoom
assert "requestFull ? 0u : requestedEdge" not in zoom
prefetch = function_body(main, "void BlockSpeculativePrefetchForDetailUpgrade()")
assert "CancelSpeculativePrefetch();" in prefetch
assert "detailUpgradeBlocksPrefetch_" in main

# RAW/DNG uses one WB normalization, explicit invalid-output fallback and one orientation contract.
for token in ("InvalidOutput", "ValidateRawCoreResult"):
    assert token in raw_core_h
assert "ValidateRawCoreResult(*result, error)" in raw_core
assert "ResolveRawWhiteBalance" in raw_adapter
assert "NormalizeCameraWhiteBalance" in raw_worker
assert "multipliers[3] = multipliers[1]" in wb
for token in ("OrientedRawDimensions", "MapOrientedRawPixelToSource"):
    assert token in orientation
assert "const UINT sourceOrientation = ReadRawSourceOrientation(source);" in raw_worker
assert "outputPath, rawCoreProduction.result, sourceOrientation" in raw_worker
assert "WriteLibRawBitmap(outputPath, *image, sourceOrientation)" in raw_worker

# PSD foreground browsing is preview-first; full composite remains authoritative in upgrade lane.
assert "bool preferEmbeddedPsdPreview = false;" in image_decode
legacy_decode = function_body(main, "HRESULT DecodeImageFileLegacy(")
psd_start = legacy_decode.index("if (IsPsdExtension(path)) {")
psd = legacy_decode[psd_start:]
assert psd.index("if (preferEmbeddedPsdPreview)") < psd.index("DecodePsdComposite(")
assert "DecodeEmbeddedPreview(" in psd
assert "(y & 31u)" not in function_body(main, "HRESULT DecodePsdComposite(")
assert "if (shouldCancel && shouldCancel())" in function_body(main, "HRESULT DecodePsdComposite(")
psd_decode = function_body(main, "HRESULT DecodePsdComposite(")
async_ready = function_body(main, "void HandleAsyncImageReady(")
profile_at = psd_decode.index("SafeDefaultCmykProfile")
arithmetic_at = psd_decode.index("255u - std::min<UINT>(255u, c + k)")
assert profile_at < arithmetic_at
assert "merely landing on a PSD must never launch a hidden heavyweight job" in async_ready
assert "ArmCurrentFullUpgrade(250u, 0u);" not in async_ready
assert "fromRawPreview = !psd && IsRawExtension(path);" in main

# Confirmed migrated tombstones/dead state stay removed from the product owner.
for token in (
    "compareVersionStripCenterIndex_", "compareVersionStripSelectedIndex_",
    "compareVersionStripPressPoint_", "compareVersionStripDragPoint_",
    "compareVersionStripPressedIndex_", "compareVersionStripDragging_",
    "AutoOptimizeCacheEntry", "RestoreAutoOptimizeFromCache",
    "CaptureToolbarLiveResizeSnapshot(", "DrawToolbarLiveResizeSnapshot(",
    "SwapCompareRoleContent(", "WorkspaceStateConsistent(",
    "CompareThumbnailBrowserAnimatedRect(", "ExitPdfDocument(",
    "PrefetchPathInFlightLocked(", "PrefetchPathAnyEpochInFlightLocked(",
    "SyncComparePanFrom(", "SyncCompareZoomFrom(", "ToggleAutoOptimize(",
):
    assert token not in main, f"retired product token remains: {token}"
assert not re.search(r"\bif\s*\(\s*false\s*\)", main)
assert "&& false" not in main and "|| false" not in main and "!false" not in main

# Retired Restore V13 shim is no longer compiled and provenance names the actual pixel owner.
assert "restore_skin_v13.cpp" not in cmake
assert not (ROOT / "src/restore_skin_v13.cpp").exists()
assert not (ROOT / "src/restore_skin_v13.h").exists()
assert "owned exclusively by the staged official restore_sdk.dll ABI 1.1 runtime" in provenance

# Formal Restore SDK staging is fully local to Qiewer's pinned vendor sources.
for token in (
    "third_party\\restore_sdk",
    "third_party\\xtl-0.8.0",
    "third_party\\xtensor-0.26.0",
    "UPSTREAM_AUTHORITY.txt",
    "RESTORE_XTL_LOCAL_ROOT",
    "RESTORE_XTENSOR_LOCAL_ROOT",
    "FETCHCONTENT_FULLY_DISCONNECTED=ON",
):
    assert token in stage_restore, f"offline Restore dependency staging token missing: {token}"
assert "& git clone" not in stage_restore
assert "QIEWER_RESTORECOLOR_SOURCE" not in stage_restore
assert "QIEWER_XTL_SOURCE" not in stage_restore
assert "QIEWER_XTENSOR_SOURCE" not in stage_restore
assert "https://github.com/xtensor-stack" not in stage_restore
assert "Invoke-WebRequest" not in stage_restore and "Start-BitsTransfer" not in stage_restore


# Formal Release dependency bootstrap is offline-first and reuses only bounded local Qiewer caches.
for token in (
    "QIEWER_DEP_CACHE_ROOT",
    "test_artifacts",
    "tinyexr-v1.0.13",
    "LibRaw-0.22.2-Win64.zip",
    "libjpeg-turbo-3.2.0.tar.gz",
    "zstd-v1.5.7-win64.zip",
    "opencv-4.13.0-windows.exe",
    "_deps\\pdfium",
    "QiewerAdvancedPreview\\_deps\\openexr-install",
    "No network download was attempted",
):
    assert token in bootstrap_core, f"offline core bootstrap token missing: {token}"
for token in ("curl.exe", "Invoke-WebRequest", "Start-BitsTransfer", "git clone"):
    assert token not in bootstrap_core, f"formal core bootstrap must not use network helper: {token}"
assert "[switch]$Offline" in bootstrap_deps
assert "Pinned archive is missing in offline mode" in bootstrap_deps
assert "Pinned large archive is missing in offline mode" in bootstrap_deps
assert 'setup_pdfium_runtime.ps1") -Offline' in bootstrap_deps
assert 'prepare_deps.ps1") -Offline' in bootstrap_deps
assert "tools\\bootstrap_deps.ps1 -Offline" in release_bat
assert "[switch]$Offline" in pdfium_setup and "missing in offline mode" in pdfium_setup
assert "param([switch]$Offline)" in preview_prepare and "missing in offline mode" in preview_prepare

print(f"PASS: Qiewer {version} root-cause closure contract")
