from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')
CACHE = (ROOT / 'src/image_cache_runtime.h').read_text(encoding='utf-8')


def section(begin: str, end: str) -> str:
    i = MAIN.find(begin)
    assert i >= 0, f'missing {begin}'
    j = MAIN.find(end, i + len(begin))
    assert j >= 0, f'missing {end}'
    return MAIN[i:j]

for token in (
    'FindCpuImageEquivalent', 'CachedIdentitySnapshot', 'CacheIdentitySnapshot',
    'InvalidateCpuPaths', 'EraseSequenceProxyCpuImage',
    'LookupInteractiveDisplayProxy', 'RecalculateCpuBytes',
    'ClearCurrentCachePath',
):
    assert token in CACHE, token

# Raw CPU cache container/counter/reference access must not be public anymore.
for forbidden in (
    'CpuCache() noexcept', 'CacheIdentity() noexcept', 'CacheLastUse() noexcept',
    'std::uint64_t& CacheUseCounter() noexcept', 'std::size_t& CacheBytes() noexcept',
    'ProtectedCachePaths() noexcept', 'CurrentCachePath() noexcept',
):
    assert forbidden not in CACHE, forbidden
for forbidden in (
    'imageCache_.CpuCache()', 'imageCache_.CacheIdentity()', 'imageCache_.CacheLastUse()',
    'imageCache_.CacheUseCounter()', 'imageCache_.CacheBytes()',
    'imageCache_.ProtectedCachePaths()', 'imageCache_.CurrentCachePath()',
):
    assert forbidden not in MAIN, forbidden

thumb_source = section('std::shared_ptr<DecodedImage> TemporaryGroupThumbnailSourceImage(',
                       'void HandleTemporaryGroupThumbnailCacheWriteReady(')
assert 'imageCache_.FindCpuImageEquivalent(' in thumb_source

sequence_upload = section('bool UploadSequenceFrameToGpu(', 'size_t UploadSequenceFramesToGpu(')
assert 'imageCache_.CachedIdentitySnapshot(path)' in sequence_upload

invalidate = section('void InvalidateCachedPaths(', 'void InvalidateCachedPath(')
assert 'imageCache_.InvalidateCpuPaths(pathMatches);' in invalidate

folder_scan = section('void QueueFolderScan(', 'void HandleFolderScanReady(')
assert 'imageCache_.CacheIdentitySnapshot()' in folder_scan

release_sequence = section('void ReleaseSequenceCpuCopyIfGpuResident(', 'void RefreshSequencePlaybackMode(')
assert 'imageCache_.EraseSequenceProxyCpuImage(' in release_sequence

demote = section('bool DemoteCurrentDetailToInteractiveProxyForGesture()',
                 'void StartSmoothZoom(')
assert 'imageCache_.LookupInteractiveDisplayProxy(path)' in demote

assert 'imageCache_.ClearCurrentCachePath();' in MAIN
assert 'imageCache_.RecalculateCpuBytes();' in MAIN

# The legacy shared lock remains only as a synchronization boundary for thumbnail/ICC
# state that still lives in ViewerApp; it is not a path to raw CPU cache storage.
assert 'std::mutex& CacheMutex() noexcept' in CACHE

print('PASS: Phase 9 CPU cache behavior is encapsulated while legacy thumbnail/ICC synchronization remains explicit')
