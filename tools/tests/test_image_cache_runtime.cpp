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
    identity.hasStableFileId = true;
    identity.volumeSerialNumber = 7u;
    identity.fileIndex = 11u;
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

    const std::size_t nativeCountBeforeDualResidency = runtime.CpuNativeCountSnapshot();
    auto native = std::make_shared<fasticc::DecodedImage>();
    native->srgbPixels.resize(256u);
    runtime.StoreCpuImage(L"proxy", native, identity, false);
    assert(runtime.PeekCpuImage(L"proxy") == native);
    assert(runtime.LookupInteractiveDisplayProxy(L"proxy").image == proxy);
    const fasticc::CpuNativeLookupResult nativeLookup = runtime.LookupNativeCpuImage(L"proxy", identity);
    assert(nativeLookup.image == native);
    assert(nativeLookup.identity.valid);
    assert(runtime.CpuNativeCountSnapshot() == nativeCountBeforeDualResidency + 1u);
    assert(runtime.CpuProxyCountSnapshot() == 1u);
    runtime.TrimCpuCache(8u, 100u,
        [](const std::wstring& left, const std::wstring& right) { return left == right; });
    assert(runtime.PeekCpuImage(L"proxy") == proxy);
    assert(runtime.LookupInteractiveDisplayProxy(L"proxy").image == proxy);
    assert(runtime.CpuNativeCountSnapshot() == nativeCountBeforeDualResidency);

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

    auto makeGpu = [](std::uintptr_t handle, std::size_t bytes, bool nativeDetail = false, bool sequence = false) {
        fasticc::GpuFrameEntry entry{};
        entry.bitmap = reinterpret_cast<ID2D1Bitmap*>(handle);
        entry.width = 100u;
        entry.height = 50u;
        entry.bytes = bytes;
        entry.nativeDetail = nativeDetail;
        entry.sequence = sequence;
        return entry;
    };

    runtime.StoreGpuFrame(L"proxy-a", makeGpu(1u, 8000u), releaseBitmap);
    runtime.StoreGpuFrame(L"proxy-b", makeGpu(2u, 8000u), releaseBitmap);
    runtime.StoreGpuFrame(L"native-old", makeGpu(3u, 10000u, true), releaseBitmap);
    runtime.StoreGpuFrame(L"native-current", makeGpu(4u, 20000u, true), releaseBitmap);
    assert(runtime.GpuProxyBytesSnapshot() == 16000u);
    assert(runtime.NativeGpuBytesSnapshot() == 30000u);
    assert(runtime.GpuCacheBytesSnapshot() == 46000u);

    // The protected current Native may exceed its soft budget, but it must not
    // evict the bounded Proxy base below the reserved floor. Non-current Native
    // is reclaimed first and both 8K proxies remain resident here.
    const fasticc::GpuEvictionResult trimmed = runtime.TrimGpuFrames(
        20000u, 3u, false, L"native-current",
        [](const std::wstring& left, const std::wstring& right) { return left == right; },
        [](const std::wstring&) { return false; },
        releaseBitmap);
    assert(trimmed.removedEntries == 1u);
    assert(!runtime.HasNativeGpuFrame(L"native-old"));
    assert(runtime.HasNativeGpuFrame(L"native-current"));
    assert(runtime.HasGpuFrame(L"proxy-a"));
    assert(runtime.HasGpuFrame(L"proxy-b"));
    assert(runtime.GpuProxyBytesSnapshot() == 16000u);
    assert(runtime.NativeGpuBytesSnapshot() == 20000u);
    assert(runtime.GpuCacheBytesSnapshot() == 36000u);
    assert(released == 1);

    const fasticc::GpuEvictionResult cleared = runtime.ClearGpuFrames(releaseBitmap);
    assert(cleared.removedEntries == 3u);
    assert(!runtime.HasAnyGpuFrames());
    assert(runtime.GpuCacheBytesSnapshot() == 0u);
    assert(runtime.GpuProxyBytesSnapshot() == 0u);
    assert(runtime.NativeGpuBytesSnapshot() == 0u);
    assert(released == 4);

    runtime.StoreGpuFrame(L"seq", makeGpu(5u, 4096u, false, true), releaseBitmap);
    const fasticc::GpuEvictionResult sequenceCleared = runtime.ClearGpuFrames(releaseBitmap);
    assert(sequenceCleared.removedEntries == 1u);
    assert(sequenceCleared.removedReadySequenceFrames == 1u);
    assert(released == 5);
}
