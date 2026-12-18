from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
CACHE = (ROOT / "src/image_cache_runtime.h").read_text(encoding="utf-8")


def section(begin: str, end: str) -> str:
    start = MAIN.find(begin)
    assert start >= 0, f"missing {begin}"
    finish = MAIN.find(end, start + len(begin))
    assert finish >= 0, f"missing {end}"
    return MAIN[start:finish]

# Scheduler policy/state must be behind intent-level APIs.
for token in (
    "QueuePrefetchCandidate", "WaitTakePrefetch", "TryBeginPrefetch",
    "CompletePrefetchInFlight", "RecordPrefetchFailure", "RecordPrefetchSuccess",
    "ResetPrefetchForNewEpoch", "PreparePrefetchWorkers",
    "RequestPrefetchWorkersStop", "ResetPrefetchAfterStop",
    "TryMarkPrefetchNotificationPending", "ClearPrefetchNotificationPending",
):
    assert token in CACHE, token

# Phase 7 retires the mutable scheduler surface. Read-only status methods and
# OS thread handles are allowed; queue/maps/stop/condition/tickets are not.
for forbidden in (
    "PrefetchQueue() noexcept", "PrefetchInFlight() noexcept",
    "PrefetchFailedEpoch() noexcept", "PrefetchFailureAttempts() noexcept",
    "PrefetchRetryAfterTick() noexcept", "SequenceFailedPaths() noexcept",
    "SequenceFailedCount() noexcept", "PrefetchBatchTicket() noexcept",
    "PrefetchNotificationPending() noexcept",
    "PrefetchFailureNotificationPending() noexcept",
    "PrefetchCondition() noexcept", "StopPrefetch() noexcept",
    "PrefetchThreads() noexcept",
):
    assert forbidden not in CACHE, forbidden

for forbidden in (
    "imageCache_.PrefetchQueue()", "imageCache_.PrefetchInFlight()",
    "imageCache_.PrefetchFailedEpoch()", "imageCache_.PrefetchFailureAttempts()",
    "imageCache_.PrefetchRetryAfterTick()", "imageCache_.SequenceFailedPaths()",
    "imageCache_.PrefetchBatchTicket()", "imageCache_.PrefetchCondition()",
    "imageCache_.StopPrefetch()", "imageCache_.PrefetchThreads()",
):
    assert forbidden not in MAIN, forbidden

worker = section("void StartPrefetchWorker()", "void RequestPrefetchWorkersStop()")
for token in (
    "imageCache_.PreparePrefetchWorkers(workerCount);",
    "imageCache_.WaitTakePrefetch(",
    "imageCache_.TryBeginPrefetch(",
    "imageCache_.CompletePrefetchInFlight(request.key, request.epoch);",
    "imageCache_.RecordPrefetchFailure(",
    "imageCache_.RecordPrefetchSuccess(request.key, request.sequenceProxy);",
    "imageCache_.TryMarkPrefetchNotificationPending(false)",
    "imageCache_.TryMarkPrefetchNotificationPending(true)",
    "imageCache_.StoreCpuImageIfPrefetchCurrent(",
):
    assert token in worker, token

# Speculative admission carries the existing epoch into the cache owner.
# The owner checks it under the same lock as storage; ordinary foreground
# StoreCpuImage is intentionally a separate entry. Production case 13 also
# pauses a real producer across RAW/JPG alias invalidation to test this race.
prefetch_store = worker.split("imageCache_.StoreCpuImageIfPrefetchCurrent(", 1)[1].split(");", 1)[0]
assert "request.epoch" in prefetch_store
assert "false" in prefetch_store  # speculative work cannot select the current image
admission = CACHE.split("bool StoreCpuImageIfPrefetchCurrent(", 1)[1].split("private:", 1)[0]
assert "lock(cacheMutex_)" in admission
assert "epoch != prefetchEpoch_.load" in admission
assert "StoreCpuImageLocked" in admission

# Scheduler cancellation must preserve old in-flight ownership until the worker
# unwinds, while clearing queued/retry state for the new epoch.
cancel = section("void CancelSpeculativePrefetch()", "void PauseSpeculativePrefetchForViewportInteraction(")
assert "imageCache_.ResetPrefetchForNewEpoch(" in cancel
assert "Preserve in-flight ownership until the cancelled worker unwinds" in CACHE
assert "prefetchInFlight_.clear();" not in CACHE[CACHE.find("void ResetPrefetchForNewEpoch"):CACHE.find("void ClearCpuAndPrefetchBookkeepingForContextChange")]

stop = section("void RequestPrefetchWorkersStop()", "static size_t DecodedImageByteSize")
assert "imageCache_.RequestPrefetchWorkersStop();" in stop
assert "imageCache_.ResetPrefetchAfterStop();" in stop

# Context/cache invalidation may clear speculative queue/failure bookkeeping but
# must not expose those containers back to ViewerApp.
clear_all = section("void ClearAllMemoryCaches(bool reloadCurrent)", "void OpenSettings(")
assert "imageCache_.ClearCpuAndPrefetchBookkeepingForContextChange();" in clear_all
assert "imageCache_.PrefetchQueue()" not in clear_all

print("PASS: Phase 7 prefetch scheduler behavior is encapsulated")
