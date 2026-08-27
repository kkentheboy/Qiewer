from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
LOAD = (ROOT / "src/image_load_runtime.h").read_text(encoding="utf-8")
CACHE = (ROOT / "src/image_cache_runtime.h").read_text(encoding="utf-8")


def section(begin: str, end: str) -> str:
    i = MAIN.find(begin)
    assert i >= 0, f"missing {begin}"
    j = MAIN.find(end, i + len(begin))
    assert j >= 0, f"missing {end}"
    return MAIN[i:j]

# ImageLoadRuntime must expose intent APIs and stop exposing the old mutable
# queue/generation/pending-state reference surface.
for token in (
    "CurrentGeneration()", "AdvanceGeneration()", "IsForegroundActive()",
    "QueueLatestForeground", "WaitTakeForeground", "AdvanceUpgradeEpoch",
    "QueueLatestUpgrade", "WaitTakeLatestUpgrade", "SchedulePendingFullUpgrade",
    "TakePendingFullUpgrade", "SetPendingRawNavigation", "TakePendingRawNavigation",
):
    assert token in LOAD, token
for forbidden in (
    "Generation() noexcept { return generation_; }",
    "ForegroundActive() noexcept { return foregroundActive_; }",
    "ForegroundQueue() noexcept", "ForegroundMutex() noexcept",
    "UpgradeQueue() noexcept", "UpgradeMutex() noexcept",
    "PendingFullUpgradePath() noexcept", "PendingRawNavigationPath() noexcept",
):
    assert forbidden not in LOAD, forbidden
for forbidden in (
    "imageLoad_.ForegroundQueue()", "imageLoad_.ForegroundMutex()",
    "imageLoad_.ForegroundCondition()", "imageLoad_.UpgradeQueue()",
    "imageLoad_.UpgradeMutex()", "imageLoad_.UpgradeCondition()",
    "imageLoad_.StopForegroundWorkers()", "imageLoad_.StopUpgradeWorker()",
):
    assert forbidden not in MAIN, forbidden

queue_current = section("void QueueCurrentDecode(", "void HandleAsyncImageReady(")
assert "imageLoad_.QueueLatestForeground(std::move(request));" in queue_current
load_worker = section("void StartLoadWorkers()", "void RequestLoadWorkersStop()")
assert "imageLoad_.WaitTakeForeground" in load_worker
upgrade_worker = section("void StartUpgradeWorker()", "void RequestUpgradeWorkerStop()")
assert "imageLoad_.WaitTakeLatestUpgrade(request)" in upgrade_worker
cancel_upgrade = section("void CancelPendingFullUpgrade()", "void ArmCurrentFullUpgrade(")
assert "imageLoad_.AdvanceUpgradeEpoch();" in cancel_upgrade
assert "imageLoad_.CancelQueuedUpgrade();" in cancel_upgrade
queue_upgrade = section("void QueueFullUpgrade(", "void QueueRecipePreviewUpgrade(")
assert "imageLoad_.QueueLatestUpgrade(std::move(request));" in queue_upgrade

# CPU cache lookup/store/trim are runtime behavior now, rather than ViewerApp
# manually mutating the cache maps. Prefetch worker internals are Phase 7 scope.
for token in ("LookupCpuImage", "StoreCpuImage", "TrimCpuCache"):
    assert token in CACHE, token
get_cache = section("std::shared_ptr<DecodedImage> GetCachedImage(", "FileIdentityRecord StoreCachedImage(")
assert "imageCache_.LookupCpuImage(" in get_cache
assert "imageCache_.CpuCache()" not in get_cache
store_cache = section("FileIdentityRecord StoreCachedImage(", "void TrimCacheLocked()")
assert "imageCache_.StoreCpuImage(" in store_cache
assert "imageCache_.CpuCache()" not in store_cache
trim_cache = section("void TrimCacheLocked()", "fasticc::UiAsyncTicket EnsurePrefetchTicket")
assert "imageCache_.TrimCpuCache(" in trim_cache
for forbidden in ("imageCache_.CpuCache()", "imageCache_.CacheBytes()", "imageCache_.CacheLastUse()"):
    assert forbidden not in trim_cache, forbidden

# Viewport/prefetch authority is now called by intent even before the worker
# scheduler itself is fully encapsulated in the next phase.
assert "imageCache_.ViewportPrefetchPaused()" not in MAIN
assert "imageCache_.PrefetchEpoch()" not in MAIN
for token in ("IsViewportPrefetchPaused", "SetViewportPrefetchPaused", "CurrentPrefetchEpoch", "AdvancePrefetchEpoch"):
    assert token in MAIN, token

print("PASS: Phase 6 image-load/cache behavior APIs are encapsulated")
