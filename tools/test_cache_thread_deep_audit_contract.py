from pathlib import Path

from viewer_app_source import read_viewer_app_main_body
ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
FILE_IDENTITY = (ROOT / 'src/file_identity.h').read_text(encoding='utf-8')
TEMP = (ROOT / 'src/temporary_group.cpp').read_text(encoding='utf-8')
OCR_OVERLAY = (ROOT / 'src/ocr/ocr_overlay.h').read_text(encoding='utf-8')
OCR_CONTROLLER = (ROOT / 'src/ocr/ocr_controller.h').read_text(encoding='utf-8')
POOL_H = (ROOT / 'src/thread_pool.h').read_text(encoding='utf-8')
TEMP_RUNTIME = (ROOT / 'src/temporary_group_runtime.h').read_text(encoding='utf-8')
COMPARE_RUNTIME = (ROOT / 'src/compare_session_runtime.h').read_text(encoding='utf-8')
FOLDER_RUNTIME = (ROOT / 'src/folder_browse_runtime.h').read_text(encoding='utf-8')

# AsyncLoadResult stores FileIdentityRecord by value. The complete type now lives in the
# shared file_identity module and main imports it before declaring AsyncLoadResult.
assert 'struct FileIdentityRecord {' in FILE_IDENTITY
assert '#include "file_identity.h"' in MAIN
assert MAIN.index('using fasticc::FileIdentityRecord;') < MAIN.index('struct AsyncLoadResult {')

# Cache budget / cleanup invariants.
assert 'totalBudget / 8u' in MAIN
assert 'MaximumGpuCacheBytes()' in MAIN
assert 'constexpr std::size_t kMaximumTemporaryGroupThumbnailWriters = 2u;' in TEMP_RUNTIME
assert 'void ClearFallbackImages() { fallbackImages_.clear(); }' in TEMP_RUNTIME
for token in ['animationDisplayFrameCache_.clear()', 'blackWhiteFrameScratch_.clear()']:
    assert token in MAIN, token

# UI cache hits must not synchronously stat the filesystem.
get_cache = MAIN[MAIN.index('std::shared_ptr<DecodedImage> GetCachedImage('):MAIN.index('FileIdentityRecord StoreCachedImage(', MAIN.index('std::shared_ptr<DecodedImage> GetCachedImage('))]
assert 'QueryFileIdentity' not in get_cache
assert 'CachedFolderIdentity(path)' in get_cache
for dead_cache in ['AutoOptimizeCacheEntry', 'StoreAutoOptimizeCacheEntry',
                   'RestoreAutoOptimizeFromCache', 'TrimAutoOptimizeCache', 'autoOptimizeCache_']:
    assert dead_cache not in MAIN, dead_cache

# Latest-only / cancellable lanes for repeated operations.
for token in ['StartTemporaryGroupAvailabilityWorker', 'StartInitialPathResolveWorker',
              'StartCompareLoadWorker', 'StartMonitorColorRefreshWorker', 'StartChromaPreviewWorker']:
    assert token in MAIN, token
assert 'CancelCompareDetailUpgradeIo(roleIndex);' in MAIN
assert 'struct CompareUpgradeThreadEntry' in COMPARE_RUNTIME
assert 'clipboardCopyBusy_' in MAIN

# Worker liveness and shutdown must not treat joinable as alive forever.
assert 'ThreadHasExited(std::thread& worker)' in MAIN
assert 'StopRecipeSaveWorker()' in MAIN
assert 'GlobalThreadPool().Shutdown(true)' in MAIN
assert 'void Shutdown(bool discardPending = true) noexcept;' in POOL_H

# Animation ICC is bounded/background, not a full duplicate cache.
assert 'ManagedAnimationFrameCacheLimit' in MAIN
assert 'QueueAnimationColorWindow' in MAIN

# File fingerprint snapshot access is synchronized.
assert 'folderFingerprintMutex_' in FOLDER_RUNTIME
assert 'std::lock_guard<std::mutex> lock(folderFingerprintMutex_)' in FOLDER_RUNTIME

# Known zombies removed.
for dead in ['temporaryGroupResolvedFallbackPaths_', 'TemporaryGroupSourceFingerprint',
             'textFontPointSize_', 'IsResultVisible() const noexcept', 'IsRunning() const noexcept']:
    assert dead not in MAIN + TEMP + OCR_OVERLAY + OCR_CONTROLLER, dead

print('CACHE/THREAD/DEAD-CODE DEEP AUDIT CONTRACT PASSED')
