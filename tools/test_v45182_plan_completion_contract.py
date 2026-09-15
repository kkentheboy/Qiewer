from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8-sig")

main = read("src/main.cpp")
image_load = read("src/image_load_runtime.h")
image_cache = read("src/image_cache_runtime.h")
raw_worker = read("src/raw_worker.cpp")
raw_adapter_h = read("src/raw_core/raw_core_libraw_adapter.h")
raw_adapter = read("src/raw_core/raw_core_libraw_adapter.cpp")
ownership = read("docs/QIEWER_OWNERSHIP_MATRIX.md")
async_rules = read("docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md")
version = read("version.iss")
cmake = read("CMakeLists.txt")
manifest = read("resources/app.manifest")
resource = read("resources/app.rc")

# Version identity.
assert '#define QiewerVersion "4.5.184"' in version
assert 'set(QIEWER_VERSION "4.5.184")' in cmake
assert 'version="4.5.184.0"' in manifest
assert 'FILEVERSION 4,5,184,0' in resource

# Edit readiness: exact presented identity is the final safety gate. Same-source
# browse/detail promotions are retired instead of blanket-blocking the workspace.
ready = main[main.index('bool IsCurrentImageReadyForEditing()'):main.index('bool SequenceBufferingInteractionLocked()')]
assert 'presentedSourceMatches' in ready
assert 'currentImageMatchesSource_' in ready
assert 'imageLoad_.IsForegroundActive()' not in ready
for token in (
    'void CancelBrowseQualityWorkForEdit()',
    'void TryResumePendingEditWorkspaceRequest()',
    'pendingEditWorkspaceRequestPath_',
    '正在完成当前图片，加载完成后自动进入编辑',
    'viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Upgrade)',
    'imageLoad_.CancelForegroundForCurrentGeneration()',
):
    assert token in main

# Navigation/presentation diagnostics distinguish input -> request -> cache -> commit -> full present.
for token in ('NAV_INPUT', 'NAV_REQUEST', 'NAV_CACHE', 'NAV_COMMIT', 'NAV_PRESENT', 'PRESENT_PAINT'):
    assert token in main
assert 'navigationInputSerial_' in main and 'navigationPresentedSerial_' in main
assert 'full=' in main and 'rc=' in main and 'bitmap=' in main

# Task/resource lifecycle telemetry is diagnostic-only but covers queue/in-flight,
# cache bytes, process memory/thread/handle pressure and retirement latency.
for token in (
    'MarkForegroundWorkerStarted', 'MarkForegroundWorkerFinished',
    'MarkUpgradeWorkerStarted', 'MarkUpgradeWorkerFinished',
    'PendingForegroundQueueCount', 'PendingUpgradeQueueCount',
):
    assert token in image_load
for token in ('CpuCacheBytesSnapshot', 'GpuCacheBytesSnapshot', 'PendingPrefetchCount', 'InFlightPrefetchCount'):
    assert token in image_cache
for token in (
    'PIPELINE_STATE', 'workingSetBytes=', 'privateBytes=', 'processThreads=',
    'processHandles=', 'currentDecodedBytes=', 'thumbCacheBytes=', 'gpuCacheBytes=',
    'event=finish discarded=', 'elapsedMs=',
):
    assert token in main
assert '#include <psapi.h>' in main and '#include <tlhelp32.h>' in main
assert re.search(r'target_link_libraries\(Qiewer PRIVATE[\s\S]*?\bpsapi\b', cmake)

# Normal-2D/preview black-background state is explicitly observable.
assert 'RENDER_BG' in main
assert 'L\"clear=\" + std::wstring(previewBackdropBlack ? L\"black\" : L\"gray\")' in main
for token in ('normal2D=', 'previewSurface=', 'advanced=', 'pending='):
    assert token in main

# RAW/CR2/DNG diagnostics: parent records decode provenance + gross pixel content;
# RawCore/LibRaw adapter records Bayer/non-Bayer, WB authority and matrix availability.
assert 'void LogRawVisualDiagnostics' in main
for token in ('RAW_VISUAL', 'nonBlackPermille=', 'chromaPermille=', 'sourceWidth=', 'helperFallback='):
    assert token in main
assert 'usedEmbeddedRawPreview' in main
assert 'full-developed' in main and 'embedded-preview' in main and 'isolated-preview' in main
assert 'struct RawCoreInputDiagnostics' in raw_adapter_h
for token in ('classicBayer', 'cameraWhiteBalanceValid', 'fallbackWhiteBalanceValid', 'cameraMatrixUsable'):
    assert token in raw_adapter_h
for token in ('RAW_METADATA', 'type=', 'cfaFilters=', 'wbSource=', 'matrixSource=', 'libraw-rgb_cam'):
    assert token in raw_worker
assert 'input.cfaFilters = idata.filters;' in raw_adapter
assert 'input.classicBayer =' in raw_adapter

# RAF/main-canvas provenance stays separate from Explorer/badged thumbnail pixels.
feedback = main[main.index('void StartFastBrowseFeedbackWorker()'):main.index('void StopFastBrowseFeedbackWorker')]
assert 'cached->second.provenance == ThumbnailPixelProvenance::QiewerClean' in feedback
assert 'ThumbnailPixelProvenance::ExplorerCache' not in feedback
assert 'qiewer-thumbnail-cache' in feedback
assert 'raw-clean-preview' in feedback
assert 'Explorer cache pixels are' in main and 'never promote them onto the main canvas' in main

# Installed Shell/Explorer acceptance is intentionally outside the product tree.
# The frozen v26 harness is bound by the handoff controller, so this source-level
# contract cannot silently expand or mutate its acceptance semantics.

# Special direct presentation paths explicitly synchronize identity/epoch.
assert 'editBrowseDisplayedSourceIdentity_' in main
assert 'editBrowseDisplayedSourceIdentityPath_' in main
assert 'BeginImagePresentationEpoch(L"editor-exit-restore")' in main
assert 'BeginImagePresentationEpoch(L"save-format-conversion")' in main
assert 'BeginImagePresentationEpoch(L"compare-exit")' in main

# Current architecture documents state the same ownership rules as the implementation.
assert 'presented-source identity' in ownership
assert 'Lifecycle/resource counters and presentation/navigation serials are diagnostics only' in ownership
assert 'Diagnostic-only lifecycle/resource telemetry' in async_rules
assert 'same-source browse/detail work' in async_rules

print('PASS: Qiewer 4.5.184 final-plan completion contract')
