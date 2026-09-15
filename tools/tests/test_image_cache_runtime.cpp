#include "image_cache_runtime.h"

#include <cassert>
#include <cwctype>
#include <string>

int main() {
    fasticc::ImageCacheRuntime runtime;
    assert(runtime.CurrentPrefetchEpoch() == 1u);
    assert(runtime.AdvancePrefetchEpoch() == 2u);

    runtime.SetViewportPrefetchPaused(true);
    assert(runtime.IsViewportPrefetchPaused());
    runtime.SetViewportPrefetchPaused(false);
    assert(!runtime.IsViewportPrefetchPaused());

    auto image = std::make_shared<fasticc::DecodedImage>();
    image->srgbPixels.resize(32u);
    fasticc::FileIdentityRecord identity{};
    identity.valid = true;
    runtime.StoreCpuImage(L"a", image, identity);
    assert(runtime.PeekCpuImage(L"a") == image);
    assert(runtime.FindCpuImageEquivalent(
        L"A", [](const std::wstring& left, const std::wstring& right) {
            std::wstring a = left, b = right;
            for (auto& c : a) c = static_cast<wchar_t>(std::towlower(c));
            for (auto& c : b) c = static_cast<wchar_t>(std::towlower(c));
            return a == b;
        }) == image);
    assert(runtime.CachedIdentitySnapshot(L"a").valid);
    assert(runtime.CacheIdentitySnapshot().size() == 1u);

    auto proxy = std::make_shared<fasticc::DecodedImage>();
    proxy->displayProxy = true;
    proxy->srgbPixels.resize(64u);
    runtime.StoreCpuImage(L"proxy", proxy, identity, false);
    const fasticc::CpuProxyLookupResult proxyLookup = runtime.LookupInteractiveDisplayProxy(L"proxy");
    assert(proxyLookup.image == proxy);
    assert(proxyLookup.identity.valid);

    auto sequenceProxy = std::make_shared<fasticc::DecodedImage>();
    sequenceProxy->sequenceProxy = true;
    sequenceProxy->srgbPixels.resize(48u);
    runtime.StoreCpuImage(L"seq-proxy", sequenceProxy, identity, false);
    assert(runtime.EraseSequenceProxyCpuImage(
        L"seq-proxy", [](const std::wstring& left, const std::wstring& right) { return left == right; }));
    assert(runtime.PeekCpuImage(L"seq-proxy") == nullptr);

    runtime.InvalidateCpuPaths([](const std::wstring& path) { return path == L"proxy"; });
    assert(runtime.PeekCpuImage(L"proxy") == nullptr);
    runtime.RecalculateCpuBytes();
    runtime.TrimCpuCache(
        1u, 1024u,
        [](const std::wstring& left, const std::wstring& right) { return left == right; });

    runtime.MarkPrefetchUiServiceRetryNeeded();
    assert(runtime.PrefetchUiServiceRetryNeeded());
    assert(runtime.TakePrefetchUiServiceRetryNeeded());
    assert(!runtime.PrefetchUiServiceRetryNeeded());

    fasticc::PrefetchRequest request;
    request.path = L"prefetch-a";
    request.epoch = runtime.CurrentPrefetchEpoch();
    request.maximumEdge = 720u;
    assert(runtime.QueuePrefetchCandidate(
        request, false, 0u, 8u,
        [](const std::wstring& left, const std::wstring& right) { return left == right; }));
    assert(runtime.PendingPrefetchCount() == 1u);

    fasticc::PrefetchRequest taken;
    assert(runtime.WaitTakePrefetch(
        taken, [](const fasticc::PrefetchRequest&) { return false; }, [](const fasticc::PrefetchRequest&) { return true; }));
    assert(taken.path == request.path);
    assert(runtime.PendingPrefetchCount() == 0u);
    assert(runtime.TryBeginPrefetch(taken));
    assert(runtime.InFlightPrefetchCount() == 1u);
    assert(runtime.IsPrefetchPathInFlight(taken.path, taken.epoch));
    runtime.CompletePrefetchInFlight(taken.path, taken.epoch);
    assert(runtime.InFlightPrefetchCount() == 0u);

    // Visible thumbnail failures get five retries and become terminal on six.
    for (unsigned attempt = 0; attempt < 5u; ++attempt) {
        assert(runtime.RecordPrefetchFailure(L"retry", taken.epoch, false, true, attempt * 3000u));
        assert(!runtime.IsPrefetchFailedForEpoch(L"retry", taken.epoch));
    }
    assert(runtime.RecordPrefetchFailure(L"retry", taken.epoch, false, true, 20000u));
    assert(runtime.IsPrefetchFailedForEpoch(L"retry", taken.epoch));
    runtime.ClearPrefetchFailureForPath(L"retry");
    assert(!runtime.IsPrefetchFailedForEpoch(L"retry", taken.epoch));

    assert(runtime.RecordPrefetchFailure(L"seq", taken.epoch, true, false, 0u));
    assert(runtime.IsSequencePrefetchFailed(L"seq"));
    assert(runtime.SequencePrefetchFailedCount() == 1u);
    runtime.RecordPrefetchSuccess(L"seq", true);
    assert(!runtime.IsSequencePrefetchFailed(L"seq"));
    assert(runtime.SequencePrefetchFailedCount() == 0u);

    assert(runtime.TryMarkPrefetchNotificationPending(false));
    assert(!runtime.TryMarkPrefetchNotificationPending(false));
    runtime.ClearPrefetchNotificationPending(false);
    assert(runtime.TryMarkPrefetchNotificationPending(false));
    runtime.ClearPrefetchNotificationPending(false);

    fasticc::PrefetchRequest stale;
    stale.path = L"stale";
    stale.epoch = runtime.CurrentPrefetchEpoch();
    assert(runtime.QueuePrefetchCandidate(
        stale, false, 0u, 8u,
        [](const std::wstring& left, const std::wstring& right) { return left == right; }));
    assert(runtime.PendingPrefetchCount() == 1u);
    runtime.ResetPrefetchForNewEpoch({});
    assert(runtime.PendingPrefetchCount() == 0u);

    runtime.PreparePrefetchWorkers(2u);
    assert(runtime.PrefetchWorkerThreads().size() >= 2u);
    runtime.RequestPrefetchWorkersStop();
    assert(runtime.IsPrefetchStopping());
    runtime.ResetPrefetchAfterStop();

    int released = 0;
    const auto releaseBitmap = [&](ID2D1Bitmap*) { ++released; };
    fasticc::GpuFrameEntry gpuA{};
    gpuA.bitmap = reinterpret_cast<ID2D1Bitmap*>(1);
    gpuA.width = 100u;
    gpuA.height = 50u;
    gpuA.bytes = 20000u;
    gpuA.sequence = false;
    const fasticc::GpuStoreResult firstStore = runtime.StoreGpuFrame(L"gpu-a", gpuA, releaseBitmap);
    assert(!firstStore.replaced);
    assert(runtime.HasGpuFrame(L"gpu-a"));
    assert(runtime.GpuFrameCount() == 1u);
    assert(runtime.GpuCacheBytesSnapshot() == gpuA.bytes);

    fasticc::GpuFrameEntry snapshot{};
    assert(runtime.PeekGpuFrame(L"gpu-a", snapshot));
    const std::uint64_t beforeTouch = snapshot.lastUse;
    assert(runtime.TouchGpuFrame(L"gpu-a", snapshot));
    assert(snapshot.lastUse > beforeTouch);

    fasticc::GpuFrameEntry gpuB{};
    gpuB.bitmap = reinterpret_cast<ID2D1Bitmap*>(2);
    gpuB.width = 80u;
    gpuB.height = 40u;
    gpuB.bytes = 12800u;
    gpuB.sequence = true;
    const fasticc::GpuStoreResult secondStore = runtime.StoreGpuFrame(L"gpu-b", gpuB, releaseBitmap);
    assert(!secondStore.replaced);
    assert(runtime.HasGpuFrameEntry(L"gpu-b"));

    const fasticc::GpuEvictionResult trimmed = runtime.TrimGpuFrames(
        gpuB.bytes, 3u, true, L"gpu-b",
        [](const std::wstring& left, const std::wstring& right) { return left == right; },
        [](const std::wstring&) { return false; },
        releaseBitmap);
    assert(trimmed.removedEntries == 1u);
    assert(!runtime.HasGpuFrameEntry(L"gpu-a"));
    assert(runtime.HasGpuFrame(L"gpu-b"));
    assert(released == 1);

    const fasticc::GpuEvictionResult cleared = runtime.ClearGpuFrames(releaseBitmap);
    assert(cleared.removedEntries == 1u);
    assert(cleared.removedReadySequenceFrames == 1u);
    assert(!runtime.HasAnyGpuFrames());
    assert(runtime.GpuCacheBytesSnapshot() == 0u);
    assert(released == 2);
}
