#include "image_cache_runtime.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <chrono>
#include <cassert>
#include <cwctype>
#include <string>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>
#include <type_traits>

using ThumbnailSyncLease = fasticc::ImageCacheRuntime::ThumbnailSyncLease;
static_assert(!std::is_copy_constructible_v<ThumbnailSyncLease>);
static_assert(!std::is_copy_assignable_v<ThumbnailSyncLease>);
static_assert(!std::is_move_constructible_v<ThumbnailSyncLease>);
static_assert(!std::is_move_assignable_v<ThumbnailSyncLease>);

namespace {
fasticc::LogicalPathKey K(const std::wstring& path) {
    return fasticc::MakeLogicalPathKey(path, L"C:\\cache-tests", fasticc::PathCasePolicy::Insensitive);
}

std::shared_ptr<fasticc::DecodedImage> MakeRawPreview(UINT width = 16u, UINT height = 8u) {
    auto image = std::make_shared<fasticc::DecodedImage>();
    image->width = width;
    image->height = height;
    image->sourceWidth = width * 4u;
    image->sourceHeight = height * 4u;
    image->maximumDecodedEdge = (std::max)(width, height);
    image->fromRawPreview = true;
    image->displayProxy = true;
    const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
    image->srgbPixels.assign(bytes, 128u);
    image->displayPixels.assign(bytes, 129u);
    return image;
}

std::shared_ptr<fasticc::DecodedImage> MakeAnimationPayload(
    UINT width, UINT height, bool playable) {
    auto image = std::make_shared<fasticc::DecodedImage>();
    image->width = width;
    image->height = height;
    image->sourceWidth = 1600u;
    image->sourceHeight = 900u;
    image->maximumDecodedEdge = (std::max)(width, height);
    image->displayProxy = true;
    image->animationSource = true;
    const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
    image->srgbPixels.assign(bytes, 1u);
    image->displayPixels.assign(bytes, 2u);
    if (playable) {
        image->animationSrgbFrames = {image->srgbPixels, image->srgbPixels};
        image->animationDisplayFrames = {image->displayPixels, image->displayPixels};
        image->animationDelaysMs = {40u, 40u};
    }
    return image;
}
}
int main() {
    fasticc::ImageCacheRuntime runtime;
    assert(runtime.CurrentPrefetchEpoch() == 1u);
    assert(runtime.AdvancePrefetchEpoch() == 2u);

    // Bounded RAW prefetch must not repeat a successful but untrusted or
    // undersized isolated preview in the same source/epoch/quality window.
    {
        fasticc::ImageCacheRuntime cache;
        const auto key = K(L"small-embedded.nef");
        const auto sourceKey = K(L"small-embedded.jpg");
        fasticc::FileIdentityRecord identity{};
        identity.valid = true;
        identity.hasStableFileId = true;
        identity.volumeSerialNumber = 21u;
        identity.fileIndex = 210u;
        identity.fileSize = 4096u;
        const auto epoch = cache.CurrentPrefetchEpoch();
        assert(!cache.RawViewportSaturated(key, identity, epoch, 4733u));
        cache.RecordRawViewportSaturation(key, identity, epoch, 4733u, sourceKey);
        assert(cache.RawViewportSaturated(key, identity, epoch, 4733u, sourceKey));
        assert(cache.RawViewportSaturated(key, identity, epoch, 1920u, sourceKey));
        assert(!cache.RawViewportSaturated(key, identity, epoch, 1920u));
        assert(!cache.RawViewportSaturated(key, identity, epoch, 5000u, sourceKey));
        // A lower-quality completion cannot weaken a stronger terminal marker.
        cache.RecordRawViewportSaturation(key, identity, epoch, 1920u, sourceKey);
        assert(cache.RawViewportSaturated(key, identity, epoch, 4733u, sourceKey));
        const auto untrusted = MakeRawPreview();
        assert(cache.StoreCpuImage(key, untrusted, identity, false,
            fasticc::RawPreviewAuthority::Unknown));
        assert(!cache.CanReuseRawPreview(key, identity, 16u));
        fasticc::PrefetchRequest retry;
        retry.path = key.DisplayPath();
        retry.key = key;
        retry.epoch = epoch;
        retry.maximumEdge = 4733u;
        retry.fitViewportWidth = 1280u;
        retry.fitViewportHeight = 720u;
        retry.viewportSourceKey = sourceKey;
        assert(!cache.QueuePrefetchCandidate(retry, false, 0u, 8u, false, &identity));
        const auto differentSourceKey = K(L"small-embedded.jpeg");
        assert(!cache.RawViewportSaturated(
            key, identity, epoch, retry.maximumEdge, differentSourceKey));
        auto differentSourceRequest = retry;
        differentSourceRequest.viewportSourceKey = differentSourceKey;
        assert(cache.QueuePrefetchCandidate(
            differentSourceRequest, false, 0u, 8u, false, &identity));
        cache.ClearQueuedPrefetch();
        auto changed = identity;
        changed.fileIndex++;
        assert(!cache.RawViewportSaturated(key, changed, epoch, 4733u, sourceKey));
        assert(cache.QueuePrefetchCandidate(retry, false, 0u, 8u, false, &changed));
        cache.ClearQueuedPrefetch();
        const auto nextEpoch = cache.AdvancePrefetchEpoch();
        assert(!cache.RawViewportSaturated(key, identity, nextEpoch, 4733u));
        assert(!cache.RawViewportSaturated(key, identity, epoch, 4733u, sourceKey));
        retry.epoch = nextEpoch;
        assert(cache.QueuePrefetchCandidate(retry, false, 0u, 8u, false, &identity));
    }

    // A queued request can predate the terminal marker. The worker's second
    // admission check must reject it atomically after taking it from the queue.
    {
        fasticc::ImageCacheRuntime cache;
        const auto key = K(L"handoff-saturation.nef");
        const auto sourceKey = K(L"handoff-saturation.jpg");
        fasticc::FileIdentityRecord identity{};
        identity.valid = true;
        identity.normalizedPath = key.DisplayPath();
        identity.fileSize = 4096u;
        fasticc::PrefetchRequest queued;
        queued.path = key.DisplayPath();
        queued.key = key;
        queued.epoch = cache.CurrentPrefetchEpoch();
        queued.maximumEdge = 4733u;
        queued.fitViewportWidth = 1280u;
        queued.fitViewportHeight = 720u;
        queued.viewportSourceKey = sourceKey;
        assert(cache.QueuePrefetchCandidate(queued, false, 0u, 8u, false, &identity));
        cache.RecordRawViewportSaturation(
            key, identity, queued.epoch, queued.maximumEdge, sourceKey);

        fasticc::PrefetchRequest taken;
        assert(cache.WaitTakePrefetch(
            taken, [](const fasticc::PrefetchRequest&) { return false; },
            [](const fasticc::PrefetchRequest&) { return true; }));
        assert(!cache.TryBeginPrefetch(taken, &identity));
        assert(cache.InFlightPrefetchCount() == 0u);

        // The marker only suppresses ViewportReady retries; it must not block
        // the independent first-frame continuation lane.
        auto firstFrame = queued;
        firstFrame.firstFrameRequest = true;
        assert(cache.QueuePrefetchCandidate(
            firstFrame, false, 1u, 8u, false, &identity));
        assert(cache.WaitTakePrefetch(
            taken, [](const fasticc::PrefetchRequest&) { return false; },
            [](const fasticc::PrefetchRequest&) { return true; }));
        assert(taken.firstFrameRequest && cache.TryBeginPrefetch(taken, &identity));
        cache.CompletePrefetchInFlight(taken.key, taken.epoch);
    }

    // A context reset retires the current-path protection together with the
    // CPU/prefetch bookkeeping. Leaving it behind would protect a path from
    // the next document's trim policy.
    {
        fasticc::ImageCacheRuntime contextCache;
        contextCache.SetCurrentCachePath(K(L"stale-current"));
        assert(contextCache.CurrentCachePathSnapshot() == K(L"stale-current"));
        contextCache.ClearCpuAndPrefetchBookkeepingForContextChange();
        assert(contextCache.CurrentCachePathSnapshot().empty());
    }

    // Animation cache completeness is independent from proxy geometry: a
    // smaller playable animation must beat a larger FirstFrameOnly payload,
    // and a late partial payload must never downgrade it.
    {
        fasticc::ImageCacheRuntime cache;
        fasticc::FileIdentityRecord identity{};
        identity.valid = true;
        identity.normalizedPath = L"animation-before";
        const auto key = K(L"animation-before");
        const auto largePartial = MakeAnimationPayload(1600u, 900u, false);
        const auto smallPlayable = MakeAnimationPayload(800u, 450u, true);
        assert(cache.StoreCpuImage(key, largePartial, identity, false));
        assert(cache.StoreCpuImage(key, smallPlayable, identity, false));
        const auto playableLookup = cache.LookupAnimationCpuImage(key, identity);
        assert(playableLookup.image == smallPlayable);
        assert(playableLookup.identity.valid);
        assert(cache.LookupInteractiveDisplayProxy(key, identity).image == smallPlayable);

        fasticc::ImageCacheRuntime downgradeCache;
        assert(downgradeCache.StoreCpuImage(key, smallPlayable, identity, false));
        const auto latePartial = MakeAnimationPayload(1600u, 900u, false);
        assert(downgradeCache.StoreCpuImage(key, latePartial, identity, false));
        assert(downgradeCache.LookupAnimationCpuImage(key, identity).image == smallPlayable);
        assert(downgradeCache.LookupInteractiveDisplayProxy(key, identity).image == smallPlayable);

        // When the complete animation occupies the Native slot and a partial
        // source occupies the proxy slot, lookup still chooses the playable
        // payload before applying any viewer geometry policy.
        fasticc::ImageCacheRuntime dualSlotCache;
        auto completeNative = MakeAnimationPayload(800u, 450u, true);
        completeNative->displayProxy = false;
        completeNative->sourceWidth = completeNative->width;
        completeNative->sourceHeight = completeNative->height;
        completeNative->maximumDecodedEdge = 0u;
        assert(dualSlotCache.StoreCpuImage(key, completeNative, identity, false));
        assert(dualSlotCache.StoreCpuImage(key, latePartial, identity, false));
        assert(dualSlotCache.LookupAnimationCpuImage(key, identity).image == completeNative);

        fasticc::ImageCacheRuntime partialOnlyCache;
        assert(partialOnlyCache.StoreCpuImage(key, largePartial, identity, false));
        assert(partialOnlyCache.LookupAnimationCpuImage(key, identity).image == largePartial);

        auto sequencePayload = MakeAnimationPayload(800u, 450u, true);
        sequencePayload->sequenceProxy = true;
        fasticc::ImageCacheRuntime excludedAnimationCache;
        assert(excludedAnimationCache.StoreCpuImage(key, sequencePayload, identity, false));
        assert(!excludedAnimationCache.LookupAnimationCpuImage(key, identity).image);

        // A static payload in either CPU slot is never returned by the
        // animation-specific lookup, even when it is the larger raster.
        fasticc::ImageCacheRuntime staticCache;
        auto staticImage = std::make_shared<fasticc::DecodedImage>();
        staticImage->width = 1600u;
        staticImage->height = 900u;
        staticImage->sourceWidth = staticImage->width;
        staticImage->sourceHeight = staticImage->height;
        staticImage->srgbPixels.resize(16u);
        assert(staticCache.StoreCpuImage(key, staticImage, identity, false));
        assert(!staticCache.LookupAnimationCpuImage(key, identity).image);

        // Identity remains the cache boundary. A mismatched snapshot evicts
        // both CPU slots instead of exposing a stale playable animation.
        auto changedIdentity = identity;
        changedIdentity.fileSize = 77u;
        assert(!cache.LookupAnimationCpuImage(key, changedIdentity).image);
        assert(!cache.PeekCpuImage(key));
    }

    {
        fasticc::ImageCacheRuntime cache;
        fasticc::FileIdentityRecord identity{};
        identity.valid = true;
        identity.normalizedPath = L"viewport";
        const auto key = K(L"viewport");
        auto ready = std::make_shared<fasticc::DecodedImage>();
        ready->width = 1600; ready->height = 1200;
        ready->sourceWidth = 8000; ready->sourceHeight = 6000; ready->displayProxy = true;
        cache.StoreCpuImage(key, ready, identity, false);
        auto fast = std::make_shared<fasticc::DecodedImage>(*ready);
        fast->width = 720; fast->height = 540;
        cache.StoreCpuImage(key, fast, identity, false);
        assert(cache.LookupInteractiveDisplayProxy(key, identity).image == ready);
        auto native = std::make_shared<fasticc::DecodedImage>(*ready);
        native->displayProxy = false; native->width = 8000; native->height = 6000;
        cache.StoreCpuImage(key, native, identity, false);
        assert(cache.LookupInteractiveDisplayProxy(key, identity).image == ready);
        assert(cache.LookupNativeCpuImage(key, identity).image == native);
        auto replacement = identity; replacement.fileSize = 999;
        cache.StoreCpuImage(key, fast, replacement, false);
        assert(cache.LookupInteractiveDisplayProxy(key, replacement).image == fast);
        assert(!cache.LookupNativeCpuImage(key, replacement).image);
    }

    // Two accepted pixel payloads stay distinct in sensitive/unknown domains.
    {
        fasticc::ImageCacheRuntime cache;
        fasticc::FileIdentityRecord first{};
        first.valid = true; first.hasStableFileId = true; first.fileIndex = 1u;
        auto second = first; second.fileIndex = 2u;
        auto red = std::make_shared<fasticc::DecodedImage>(); red->srgbPixels = {0u, 0u, 255u, 255u};
        auto blue = std::make_shared<fasticc::DecodedImage>(); blue->srgbPixels = {255u, 0u, 0u, 255u};
        const auto a = fasticc::MakeLogicalPathKey(L"C:\\sensitive\\A.jpg", L"C:\\", fasticc::PathCasePolicy::Sensitive);
        const auto b = fasticc::MakeLogicalPathKey(L"C:\\sensitive\\a.jpg", L"C:\\", fasticc::PathCasePolicy::Sensitive);
        cache.StoreCpuImage(a, red, first, false); cache.StoreCpuImage(b, blue, second, false);
        assert(cache.CpuCacheCountSnapshot() == 2u);
        assert(cache.LookupCpuImage(a, first).image == red && cache.LookupCpuImage(b, second).image == blue);
        assert(!cache.LookupCpuImage(a, {}).image);
        assert(cache.LookupCpuImage(a, first).image == red); // Unknown doesn't evict valid residency.
        auto proxy = std::make_shared<fasticc::DecodedImage>(*red); proxy->displayProxy = true;
        cache.StoreCpuImage(a, proxy, first, false);
        assert(cache.LookupInteractiveDisplayProxy(a, first).image == proxy);
        assert(!cache.LookupCpuImage(a, second).image); // External replacement invalidates every CPU quality.
        assert(!cache.LookupInteractiveDisplayProxy(a, second).image);
        assert(!cache.PeekCpuImage(a));
        cache.StoreCpuImage(K(L"photo.jpg"), red, first, false);
        cache.StoreCpuImage(K(L"./PHOTO.JPG"), proxy, first, false);
        assert(cache.LookupCpuImage(K(L"C:/CACHE-tests/x/../photo.jpg"), first).image == red);
        cache.SetCurrentCachePath(K(L"PHOTO.JPG"));
        cache.TrimCpuCache(0u, 0u);
        assert(cache.PeekCpuImage(K(L"photo.jpg")) == proxy || cache.PeekCpuImage(K(L"photo.jpg")) == red);
        int released = 0;
        const auto release = [&](ID2D1Bitmap*) { ++released; };
        fasticc::GpuFrameEntry gpu; gpu.bitmap = reinterpret_cast<ID2D1Bitmap*>(1u); gpu.identity = first;
        cache.StoreGpuFrame(K(L"photo.jpg"), gpu, release);
        cache.StoreGpuFrame(K(L"PHOTO.JPG"), gpu, release);
        assert(cache.GpuFrameCount() == 1u && released == 1);
        gpu.nativeDetail = true; cache.StoreGpuFrame(K(L"./photo.jpg"), gpu, release);
        assert(cache.GpuFrameCount() == 2u);
        cache.EraseGpuFrame(K(L"C:/cache-tests/PHOTO.jpg"), release);
        assert(!cache.HasAnyGpuFrames() && released == 3);
        fasticc::PrefetchRequest one; one.path = L"C:\\cache-tests\\photo.jpg"; one.key = K(one.path); one.epoch = cache.CurrentPrefetchEpoch();
        auto two = one; two.path = L"C:/CACHE-TESTS/./PHOTO.JPG"; two.key = K(two.path);
        assert(cache.QueuePrefetchCandidate(one, false, 0u, 8u));
        assert(!cache.QueuePrefetchCandidate(two, false, 0u, 8u));
        assert(cache.TryBeginPrefetch(one) && !cache.TryBeginPrefetch(two));
        cache.CompletePrefetchInFlight(two.key, two.epoch);
        assert(cache.InFlightPrefetchCount() == 0u);
        assert(cache.TryBeginPrefetch(one));
        cache.RecordPrefetchFailure(one.key, one.epoch, true, false, 0u);
        cache.InvalidateCpuPaths([&](const auto& candidate) { return candidate == two.key; });
        assert(cache.PendingPrefetchCount() == 0u && cache.InFlightPrefetchCount() == 1u);
        assert(!cache.IsPrefetchFailedForEpoch(two.key, two.epoch) && cache.SequencePrefetchFailedCount() == 0u);
        cache.CompletePrefetchInFlight(two.key, two.epoch);
        assert(cache.InFlightPrefetchCount() == 0u);
    }

    // Real file replacement and snapshot-only lookup. The fixture lives in this build tree.
    {
        const auto directory = std::filesystem::path(fasticc::FullPath(L".")) / L"test_artifacts" / L"b1-paths";
        std::filesystem::create_directories(directory);
        const auto path = directory / L"photo.bmp";
        const auto write = [&](const std::filesystem::path& outputPath, unsigned char pixel) {
            // A valid 1x1, 24-bit BMP, with one padded pixel row.
            const unsigned char header[] = { 'B','M',58,0,0,0,0,0,0,0,54,0,0,0,40,0,0,0,1,0,0,0,1,0,0,0,1,0,24,0,0,0,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };
            std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
            output.write(reinterpret_cast<const char*>(header), sizeof(header));
            const unsigned char row[] = {pixel, 0, 0, 0};
            output.write(reinterpret_cast<const char*>(row), sizeof(row));
            assert(output.good());
        };
        write(path, 255u);
        const auto before = fasticc::QueryFileIdentity(path.wstring());
        assert(before.valid && !before.logicalPathKey.empty());
        assert(before.logicalPathKey.CasePolicy() == fasticc::PathCasePolicy::Insensitive);
        fasticc::ImageCacheRuntime cache;
        auto pixels = std::make_shared<fasticc::DecodedImage>(); pixels->srgbPixels = {255u,0u,0u,255u};
        cache.StoreCpuImage(before.logicalPathKey, pixels, before);
        const auto alias = fasticc::MakeLogicalPathKey((directory / L"./PHOTO.BMP").wstring(), L"C:\\", before.logicalPathKey.CasePolicy());
        assert(cache.LookupCpuImage(alias, before).image == pixels);
        const auto replacement = directory / L"replacement.bmp";
        write(replacement, 0u);
        assert(MoveFileExW(replacement.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
        const auto after = fasticc::QueryFileIdentity(path.wstring());
        assert(after.valid && !fasticc::SameFileIdentity(before, after));
        // Supplying an old snapshot deliberately still finds pixels: lookup does no implicit filesystem query.
        assert(cache.LookupCpuImage(alias, before).image == pixels);
        assert(!cache.LookupCpuImage(alias, after).image && !cache.PeekCpuImage(alias));
    }

    // Optional native NTFS case-sensitivity fixture, limited to this build's files.
    {
        const auto directory = std::filesystem::path(fasticc::FullPath(L".")) / L"test_artifacts" / L"b1-sensitive";
        std::filesystem::create_directories(directory);
        HANDLE handle = CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        FILE_CASE_SENSITIVE_INFO flags{FILE_CS_FLAG_CASE_SENSITIVE_DIR};
        const bool enabled = handle != INVALID_HANDLE_VALUE && SetFileInformationByHandle(handle, FileCaseSensitiveInfo, &flags, sizeof(flags));
        const DWORD error = enabled ? ERROR_SUCCESS : GetLastError();
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        if (enabled) {
            std::ofstream(directory / L"A.bmp", std::ios::binary | std::ios::trunc).put('A');
            std::ofstream(directory / L"a.bmp", std::ios::binary | std::ios::trunc).put('a');
            const auto upper = fasticc::QueryFileIdentity((directory / L"A.bmp").wstring());
            const auto lower = fasticc::QueryFileIdentity((directory / L"a.bmp").wstring());
            assert(upper.valid && lower.valid && !fasticc::SameFileIdentity(upper, lower));
            assert(upper.logicalPathKey.CasePolicy() == fasticc::PathCasePolicy::Sensitive);
            assert(lower.logicalPathKey.CasePolicy() == fasticc::PathCasePolicy::Sensitive);
            fasticc::ImageCacheRuntime cache;
            auto a = std::make_shared<fasticc::DecodedImage>(); a->srgbPixels = {1u,0u,0u,255u};
            auto b = std::make_shared<fasticc::DecodedImage>(); b->srgbPixels = {2u,0u,0u,255u};
            cache.StoreCpuImage(upper.logicalPathKey, a, upper); cache.StoreCpuImage(lower.logicalPathKey, b, lower);
            assert(cache.CpuCacheCountSnapshot() == 2u);
            assert(cache.LookupCpuImage(upper.logicalPathKey, upper).image == a);
            assert(cache.LookupCpuImage(lower.logicalPathKey, lower).image == b);
            std::cout << "CASE_SENSITIVE_DIRECTORY=PASS\n";
        } else std::cout << "CASE_SENSITIVE_DIRECTORY=NOT_TESTED error=" << error << "\n";
    }

    // Terminal ordinary prefetch failure blocks duplicate requeue only for its
    // owning epoch. It is failure bookkeeping, not a substitute for Viewport
    // Ready in the viewer's strict N±1/N±2 idle-Native admission gate.
    {
        fasticc::ImageCacheRuntime cache;
        const auto key = K(L"broken-hot-ring.jpg");
        const auto epoch = cache.CurrentPrefetchEpoch();
        assert(cache.RecordPrefetchFailure(key, epoch, false, false, 0u));
        assert(cache.IsPrefetchFailedForEpoch(key, epoch));
        fasticc::PrefetchRequest retry;
        retry.path = key.DisplayPath();
        retry.key = key;
        retry.epoch = epoch;
        assert(!cache.QueuePrefetchCandidate(retry, false, 0u, 8u));
        const auto nextEpoch = cache.AdvancePrefetchEpoch();
        assert(nextEpoch != epoch);
        assert(!cache.IsPrefetchFailedForEpoch(key, nextEpoch));
        retry.epoch = nextEpoch;
        assert(cache.QueuePrefetchCandidate(retry, false, 0u, 8u));
    }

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
    runtime.StoreCpuImage(K(L"a"), image, identity);
    assert(runtime.PeekCpuImage(K(L"a")) == image);
    assert(runtime.LookupCpuImage(K(L"A"), identity).image == image);
    assert(runtime.CachedIdentitySnapshot(K(L"a")).valid);
    assert(runtime.CacheIdentitySnapshot().size() == 1u);

    auto proxy = std::make_shared<fasticc::DecodedImage>();
    proxy->displayProxy = true;
    proxy->srgbPixels.resize(64u);
    runtime.StoreCpuImage(K(L"proxy"), proxy, identity, false);
    const fasticc::CpuProxyLookupResult proxyLookup = runtime.LookupInteractiveDisplayProxy(K(L"proxy"), identity);
    assert(proxyLookup.image == proxy);
    assert(proxyLookup.identity.valid);

    const std::size_t nativeCountBeforeDualResidency = runtime.CpuNativeCountSnapshot();
    auto native = std::make_shared<fasticc::DecodedImage>();
    native->srgbPixels.resize(256u);
    runtime.StoreCpuImage(K(L"proxy"), native, identity, false);
    assert(runtime.PeekCpuImage(K(L"proxy")) == native);
    assert(runtime.LookupInteractiveDisplayProxy(K(L"proxy"), identity).image == proxy);
    const fasticc::CpuNativeLookupResult nativeLookup = runtime.LookupNativeCpuImage(K(L"proxy"), identity);
    assert(nativeLookup.image == native);
    assert(nativeLookup.identity.valid);
    assert(runtime.CpuNativeCountSnapshot() == nativeCountBeforeDualResidency + 1u);
    assert(runtime.CpuProxyCountSnapshot() == 1u);
    runtime.TrimCpuCache(8u, 100u);
    assert(runtime.PeekCpuImage(K(L"proxy")) == proxy);
    assert(runtime.LookupInteractiveDisplayProxy(K(L"proxy"), identity).image == proxy);
    assert(runtime.CpuNativeCountSnapshot() == nativeCountBeforeDualResidency);

    auto sequenceProxy = std::make_shared<fasticc::DecodedImage>();
    sequenceProxy->sequenceProxy = true;
    sequenceProxy->srgbPixels.resize(48u);
    runtime.StoreCpuImage(K(L"seq-proxy"), sequenceProxy, identity, false);
    assert(runtime.EraseSequenceProxyCpuImage(
        K(L"seq-proxy")));
    assert(runtime.PeekCpuImage(K(L"seq-proxy")) == nullptr);

    runtime.InvalidateCpuPaths([](const fasticc::LogicalPathKey& path) { return path == K(L"proxy"); });
    assert(runtime.PeekCpuImage(K(L"proxy")) == nullptr);
    runtime.RecalculateCpuBytes();
    runtime.TrimCpuCache(
        1u, 1024u);

    // N10: one quality policy must hold across CPU demand, queued work and
    // GPU replacement. A low sequence proxy remains a valid playback fallback
    // while a larger request is pending; a native source smaller than that
    // request is terminal and must not loop forever.
    {
        auto low = std::make_shared<fasticc::DecodedImage>();
        low->width = 160u;
        low->height = 120u;
        low->sourceWidth = 1600u;
        low->sourceHeight = 1200u;
        low->maximumDecodedEdge = 160u;
        low->displayProxy = true;
        low->sequenceProxy = true;
        auto high = std::make_shared<fasticc::DecodedImage>(*low);
        high->width = 640u;
        high->height = 480u;
        high->maximumDecodedEdge = 640u;
        auto nativeSmall = std::make_shared<fasticc::DecodedImage>();
        nativeSmall->width = 320u;
        nativeSmall->height = 240u;
        nativeSmall->sourceWidth = nativeSmall->width;
        nativeSmall->sourceHeight = nativeSmall->height;
        assert(!fasticc::RasterQualitySatisfies(*low, 640u));
        assert(fasticc::RasterQualitySatisfies(*high, 640u));
        assert(fasticc::RasterQualitySatisfies(*nativeSmall, 4096u));

        fasticc::ImageCacheRuntime cache;
        const auto key = K(L"sequence-quality.png");
        fasticc::FileIdentityRecord qualityIdentity;
        qualityIdentity.valid = true;
        qualityIdentity.normalizedPath = key.DisplayPath();
        cache.StoreCpuImage(key, high, qualityIdentity, false);
        cache.StoreCpuImage(key, low, qualityIdentity, false);
        assert(cache.LookupInteractiveDisplayProxy(key, qualityIdentity).image == high);
        const auto epoch = cache.CurrentPrefetchEpoch();
        fasticc::PrefetchRequest lowRequest;
        lowRequest.path = key.DisplayPath();
        lowRequest.key = key;
        lowRequest.epoch = epoch;
        lowRequest.maximumEdge = 160u;
        lowRequest.sequenceProxy = true;
        assert(cache.QueuePrefetchCandidate(lowRequest, false, 0u, 8u));
        auto highRequest = lowRequest;
        highRequest.maximumEdge = 640u;
        assert(cache.QueuePrefetchCandidate(highRequest, false, 0u, 8u));
        fasticc::PrefetchRequest taken;
        assert(cache.WaitTakePrefetch(
            taken,
            [](const fasticc::PrefetchRequest&) { return false; },
            [](const fasticc::PrefetchRequest&) { return true; }));
        assert(taken.maximumEdge == 640u && taken.sequenceProxy);

        int released = 0;
        auto release = [&](ID2D1Bitmap*) { ++released; };
        fasticc::GpuFrameEntry lowGpu;
        lowGpu.bitmap = reinterpret_cast<ID2D1Bitmap*>(1u);
        lowGpu.width = low->width;
        lowGpu.height = low->height;
        lowGpu.maximumDecodedEdge = low->maximumDecodedEdge;
        lowGpu.displayProxy = true;
        lowGpu.sequence = true;
        lowGpu.identity = qualityIdentity;
        cache.StoreGpuFrame(key, lowGpu, release);
        fasticc::GpuFrameEntry highGpu = lowGpu;
        highGpu.bitmap = reinterpret_cast<ID2D1Bitmap*>(2u);
        highGpu.width = high->width;
        highGpu.height = high->height;
        highGpu.maximumDecodedEdge = high->maximumDecodedEdge;
        cache.StoreGpuFrame(key, highGpu, release);
        fasticc::GpuFrameEntry resident;
        assert(cache.PeekGpuFrame(key, resident) && resident.width == high->width);
        fasticc::GpuFrameEntry lateLow = lowGpu;
        lateLow.bitmap = reinterpret_cast<ID2D1Bitmap*>(3u);
        cache.StoreGpuFrame(key, lateLow, release);
        assert(cache.PeekGpuFrame(key, resident) && resident.width == high->width);
        assert(released == 2); // low replaced by high, late low released on arrival
        assert(fasticc::RasterQualitySatisfies(resident, 640u));
    }

    runtime.MarkPrefetchUiServiceRetryNeeded();
    assert(runtime.PrefetchUiServiceRetryNeeded());
    assert(runtime.TakePrefetchUiServiceRetryNeeded());
    assert(!runtime.PrefetchUiServiceRetryNeeded());

    fasticc::PrefetchRequest request;
    request.path = L"prefetch-a";
    request.key = K(L"prefetch-a");
    request.epoch = runtime.CurrentPrefetchEpoch();
    request.maximumEdge = 720u;
    request.fitViewportWidth = 1280u;
    request.fitViewportHeight = 720u;
    {
        fasticc::ImageCacheRuntime cache;
        auto speculative = request;
        speculative.epoch = cache.CurrentPrefetchEpoch();
        auto visible = speculative;
        visible.maximumEdge = 384u;
        visible.fitViewportWidth = visible.fitViewportHeight = 0u;
        visible.parallelThumbnail = true;
        assert(cache.QueuePrefetchCandidate(speculative, false, 0u, 8u));
        assert(cache.QueuePrefetchCandidate(visible, false, 1u, 8u));
        assert(!cache.QueuePrefetchCandidate(speculative, false, 2u, 8u));
        assert(cache.PendingPrefetchCount() == 1u);
        assert(cache.PendingThumbnailPrefetchCount() == 1u);
        fasticc::PrefetchRequest next;
        assert(cache.WaitTakePrefetch(next, [](const auto&) { return false; },
            [](const auto&) { return true; }));
        assert(next.parallelThumbnail && next.maximumEdge == 384u);
    }
    assert(runtime.QueuePrefetchCandidate(
        request, false, 0u, 8u));
    assert(runtime.PendingPrefetchCount() == 1u);

    fasticc::PrefetchRequest taken;
    assert(runtime.WaitTakePrefetch(
        taken, [](const fasticc::PrefetchRequest&) { return false; }, [](const fasticc::PrefetchRequest&) { return true; }));
    assert(taken.path == request.path);
    assert(runtime.PendingPrefetchCount() == 0u);
    assert(runtime.TryBeginPrefetch(taken));
    assert(runtime.InFlightPrefetchCount() == 1u);
    assert(runtime.IsPrefetchPathInFlight(taken.key, taken.epoch));
    assert(runtime.IsViewportPrefetchPathInFlight(taken.key, taken.epoch));
    assert(runtime.IsViewportPrefetchPathAnyEpochInFlight(taken.key));
    assert(!runtime.IsViewportPrefetchPathInFlight(taken.key, taken.epoch + 1u));
    runtime.CompletePrefetchInFlight(taken.key, taken.epoch);
    assert(runtime.InFlightPrefetchCount() == 0u);

    // A neighbour first-frame task can be adopted for browse presentation,
    // but neither its requested Fit edge nor its viewport dimensions prove Fit.
    taken.firstFrameRequest = true;
    assert(runtime.TryBeginPrefetch(taken));
    assert(runtime.IsBrowsePrefetchPathInFlight(taken.key, taken.epoch));
    assert(!runtime.IsViewportPrefetchPathInFlight(taken.key, taken.epoch));
    assert(!runtime.PrefetchInFlightSatisfies(taken.key, taken.epoch, 720u, false));
    assert(!runtime.IsBrowsePrefetchPathInFlight(taken.key, taken.epoch + 1u));
    assert(!runtime.TryBeginPrefetch(taken));
    auto fitAfterFirst = taken;
    fitAfterFirst.firstFrameRequest = false;
    assert(runtime.QueuePrefetchCandidate(fitAfterFirst, false, 1u, 8u));
    assert(runtime.PendingPrefetchCount() == 1u);
    runtime.CompletePrefetchInFlight(taken.key, taken.epoch + 1u);
    assert(runtime.IsBrowsePrefetchPathInFlight(taken.key, taken.epoch));
    runtime.CompletePrefetchInFlight(taken.key, taken.epoch);
    assert(!runtime.IsBrowsePrefetchPathInFlight(taken.key, taken.epoch));
    fasticc::PrefetchRequest fitTaken;
    assert(runtime.WaitTakePrefetch(fitTaken,
        [](const fasticc::PrefetchRequest&) { return false; },
        [](const fasticc::PrefetchRequest&) { return true; }));
    assert(!fitTaken.firstFrameRequest && runtime.TryBeginPrefetch(fitTaken));
    assert(runtime.IsViewportPrefetchPathInFlight(fitTaken.key, fitTaken.epoch));
    assert(!runtime.QueuePrefetchCandidate(taken, false, 2u, 8u));
    runtime.CompletePrefetchInFlight(fitTaken.key, fitTaken.epoch);

    // A Fit that has not started yields its queue slot to an urgent first
    // frame. Repeated Fit scheduling cannot replace that queued first frame.
    assert(runtime.QueuePrefetchCandidate(fitAfterFirst, false, 3u, 8u));
    assert(runtime.QueuePrefetchCandidate(taken, false, 4u, 8u));
    assert(runtime.PendingPrefetchCount() == 1u);
    assert(!runtime.QueuePrefetchCandidate(fitAfterFirst, false, 5u, 8u));
    auto largerFitAfterFirst = fitAfterFirst;
    largerFitAfterFirst.maximumEdge = 1440u;
    assert(!runtime.QueuePrefetchCandidate(largerFitAfterFirst, false, 6u, 8u));
    fasticc::PrefetchRequest urgentFirst;
    assert(runtime.WaitTakePrefetch(urgentFirst,
        [](const fasticc::PrefetchRequest&) { return false; },
        [](const fasticc::PrefetchRequest&) { return true; }));
    assert(urgentFirst.firstFrameRequest);

    // Visible thumbnail failures get five retries and become terminal on six.
    for (unsigned attempt = 0; attempt < 5u; ++attempt) {
        assert(runtime.RecordPrefetchFailure(K(L"retry"), taken.epoch, false, true, attempt * 3000u));
        assert(!runtime.IsPrefetchFailedForEpoch(K(L"retry"), taken.epoch));
    }
    assert(runtime.RecordPrefetchFailure(K(L"retry"), taken.epoch, false, true, 20000u));
    assert(runtime.IsPrefetchFailedForEpoch(K(L"retry"), taken.epoch));
    runtime.ClearPrefetchFailureForPath(K(L"retry"));
    assert(!runtime.IsPrefetchFailedForEpoch(K(L"retry"), taken.epoch));

    // A missing source is distinct from a decoder failure while it is being
    // retried. The marker is epoch/path scoped and is retired by recovery.
    const auto missingPath = K(L"missing-thumbnail.jpg");
    assert(runtime.RecordPrefetchFailure(missingPath, taken.epoch, false, true, 0u, true));
    assert(runtime.IsPrefetchMissingForEpoch(missingPath, taken.epoch));
    assert(!runtime.IsPrefetchFailedForEpoch(missingPath, taken.epoch));
    assert(runtime.RecordPrefetchFailure(missingPath, taken.epoch, false, true, 3000u, false));
    assert(!runtime.IsPrefetchMissingForEpoch(missingPath, taken.epoch));
    assert(runtime.RecordPrefetchFailure(missingPath, taken.epoch, false, true, 6000u, true));
    assert(runtime.IsPrefetchMissingForEpoch(missingPath, taken.epoch));
    runtime.RecordPrefetchSuccess(missingPath, false);
    assert(!runtime.IsPrefetchMissingForEpoch(missingPath, taken.epoch));
    runtime.SetPrefetchMissingForEpoch(missingPath, taken.epoch, true);
    assert(runtime.IsPrefetchMissingForEpoch(missingPath, taken.epoch));
    runtime.SetPrefetchMissingForEpoch(missingPath, taken.epoch, false);
    assert(!runtime.IsPrefetchMissingForEpoch(missingPath, taken.epoch));

    const auto missingEpoch = runtime.CurrentPrefetchEpoch();
    assert(runtime.RecordPrefetchFailure(missingPath, missingEpoch, false, true, 9000u, true));
    const auto recoveredEpoch = runtime.AdvancePrefetchEpoch();
    assert(!runtime.IsPrefetchMissingForEpoch(missingPath, recoveredEpoch));
    runtime.SetPrefetchMissingForEpoch(missingPath, missingEpoch, true);
    assert(!runtime.IsPrefetchMissingForEpoch(missingPath, recoveredEpoch));

    assert(runtime.RecordPrefetchFailure(K(L"seq"), recoveredEpoch, true, false, 0u));
    assert(runtime.IsSequencePrefetchFailed(K(L"seq")));
    assert(runtime.SequencePrefetchFailedCount() == 1u);
    runtime.RecordPrefetchSuccess(K(L"seq"), true);
    assert(!runtime.IsSequencePrefetchFailed(K(L"seq")));
    assert(runtime.SequencePrefetchFailedCount() == 0u);

    assert(runtime.TryMarkPrefetchNotificationPending(false));
    assert(!runtime.TryMarkPrefetchNotificationPending(false));
    runtime.ClearPrefetchNotificationPending(false);
    assert(runtime.TryMarkPrefetchNotificationPending(false));
    runtime.ClearPrefetchNotificationPending(false);

    fasticc::PrefetchRequest stale;
    stale.path = L"stale";
    stale.key = K(L"stale");
    stale.epoch = runtime.CurrentPrefetchEpoch();
    assert(runtime.QueuePrefetchCandidate(
        stale, false, 0u, 8u));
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

    runtime.StoreGpuFrame(K(L"proxy-a"), makeGpu(1u, 8000u), releaseBitmap);
    runtime.StoreGpuFrame(K(L"proxy-b"), makeGpu(2u, 8000u), releaseBitmap);
    runtime.StoreGpuFrame(K(L"native-old"), makeGpu(3u, 10000u, true), releaseBitmap);
    runtime.StoreGpuFrame(K(L"native-current"), makeGpu(4u, 20000u, true), releaseBitmap);
    assert(runtime.GpuProxyBytesSnapshot() == 16000u);
    assert(runtime.NativeGpuBytesSnapshot() == 30000u);
    assert(runtime.GpuCacheBytesSnapshot() == 46000u);

    // The protected current Native may exceed its soft budget, but it must not
    // evict the bounded Proxy base below the reserved floor. Non-current Native
    // is reclaimed first and both 8K proxies remain resident here.
    const fasticc::GpuEvictionResult trimmed = runtime.TrimGpuFrames(
        20000u, 3u, false, K(L"native-current"),
        [](const fasticc::LogicalPathKey&) { return false; },
        releaseBitmap);
    assert(trimmed.removedEntries == 1u);
    assert(!runtime.HasNativeGpuFrame(K(L"native-old")));
    assert(runtime.HasNativeGpuFrame(K(L"native-current")));
    assert(runtime.HasGpuFrame(K(L"proxy-a")));
    assert(runtime.HasGpuFrame(K(L"proxy-b")));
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

    runtime.StoreGpuFrame(K(L"seq"), makeGpu(5u, 4096u, false, true), releaseBitmap);
    const fasticc::GpuEvictionResult sequenceCleared = runtime.ClearGpuFrames(releaseBitmap);
    assert(sequenceCleared.removedEntries == 1u);
    assert(sequenceCleared.removedReadySequenceFrames == 1u);
    assert(released == 5);

    // A large oldest Proxy can be ineligible while a later smaller Proxy is
    // deletable under the reserved floor. Selection must continue scanning
    // instead of abandoning the trim at the first oversized candidate.
    {
        fasticc::ImageCacheRuntime floorCache;
        int floorReleased = 0;
        const auto releaseFloorBitmap = [&](ID2D1Bitmap*) { ++floorReleased; };
        floorCache.StoreGpuFrame(K(L"large-proxy"), makeGpu(6u, 80u), releaseFloorBitmap);
        floorCache.StoreGpuFrame(K(L"small-proxy"), makeGpu(7u, 30u), releaseFloorBitmap);
        const fasticc::GpuEvictionResult floorTrimmed = floorCache.TrimGpuFrames(
            100u, 3u, false, K(L"gpu-current"),
            [](const fasticc::LogicalPathKey&) { return false; },
            releaseFloorBitmap);
        assert(floorTrimmed.removedEntries == 1u);
        assert(floorCache.HasGpuFrame(K(L"large-proxy")));
        assert(!floorCache.HasGpuFrame(K(L"small-proxy")));
        assert(floorCache.GpuProxyBytesSnapshot() == 80u);
        assert(floorCache.GpuCacheBytesSnapshot() == 80u);
        floorCache.ClearGpuFrames(releaseFloorBitmap);
        assert(floorReleased == 2);
    }
    // B2: Payload binding & rendition metadata validation
    {
        auto img1 = std::make_shared<fasticc::DecodedImage>();
        img1->width = 1920; img1->height = 1080;
        img1->sourceWidth = 3840; img1->sourceHeight = 2160;
        img1->maximumDecodedEdge = 1920;
        img1->fromPsdPreview = true;
        img1->displayProxy = true;
        img1->displayPixels = {1, 2, 3, 4};

        fasticc::GpuFrameEntry gpuEntry{};
        gpuEntry.bitmap = reinterpret_cast<ID2D1Bitmap*>(10u);
        gpuEntry.width = 1920;
        gpuEntry.height = 1080;
        gpuEntry.bytes = 1920 * 1080 * 4;
        gpuEntry.payloadBinding = img1;
        gpuEntry.displayProxy = true;
        gpuEntry.sourceWidth = 3840;
        gpuEntry.sourceHeight = 2160;
        gpuEntry.maximumDecodedEdge = 1920;
        gpuEntry.fromPsdPreview = true;
        gpuEntry.displayPrepared = true;

        // Matches identical payload
        assert(fasticc::MatchesGpuFramePayload(gpuEntry, img1));

        // Different accepted image object with same dimensions must NOT match
        auto img2 = std::make_shared<fasticc::DecodedImage>(*img1);
        assert(img2.get() != img1.get());
        assert(!fasticc::MatchesGpuFramePayload(gpuEntry, img2));

        // Variant mismatch: full resolution composite vs proxy
        auto imgComposite = std::make_shared<fasticc::DecodedImage>(*img1);
        imgComposite->displayProxy = false;
        assert(!fasticc::MatchesGpuFrameVariant(gpuEntry, *imgComposite));
        assert(!fasticc::MatchesGpuFramePayload(gpuEntry, imgComposite));

        // Ordinary raster exact live payloadBinding enforcement (expired/empty bindings fail closed)
        {
            auto raster1 = std::make_shared<fasticc::DecodedImage>();
            raster1->width = 1600;
            raster1->height = 1200;
            raster1->sourceWidth = 1600;
            raster1->sourceHeight = 1200;
            raster1->maximumDecodedEdge = 0;
            raster1->displayProxy = false;
            raster1->fromPsdPreview = false;
            raster1->fromRawPreview = false;
            raster1->displayPixels = {5, 6, 7, 8};

            fasticc::GpuFrameEntry rasterEntry{};
            rasterEntry.bitmap = reinterpret_cast<ID2D1Bitmap*>(11u);
            rasterEntry.width = raster1->width;
            rasterEntry.height = raster1->height;
            rasterEntry.bytes = static_cast<std::size_t>(raster1->width) * raster1->height * 4u;
            rasterEntry.displayProxy = false;
            rasterEntry.sourceWidth = raster1->sourceWidth;
            rasterEntry.sourceHeight = raster1->sourceHeight;
            rasterEntry.maximumDecodedEdge = 0;
            rasterEntry.fromPsdPreview = false;
            rasterEntry.fromRawPreview = false;
            rasterEntry.displayPrepared = true;

            // Default empty payloadBinding must NOT match even with identical variant
            assert(!fasticc::MatchesGpuFramePayload(rasterEntry, raster1));

            // Live binding matches exact same DecodedImage instance
            rasterEntry.payloadBinding = raster1;
            assert(fasticc::MatchesGpuFramePayload(rasterEntry, raster1));

            // Different live object with identical variant must NOT match
            auto raster2 = std::make_shared<fasticc::DecodedImage>(*raster1);
            assert(!fasticc::MatchesGpuFramePayload(rasterEntry, raster2));

            // Expired weak binding (original shared_ptr destroyed) must NOT match a new object
            raster1.reset();
            assert(rasterEntry.payloadBinding.expired());
            auto raster3 = std::make_shared<fasticc::DecodedImage>(*raster2);
            assert(!fasticc::MatchesGpuFramePayload(rasterEntry, raster2));
            assert(!fasticc::MatchesGpuFramePayload(rasterEntry, raster3));
        }

        // B2: PSD CPU cache downgrade protection
        fasticc::ImageCacheRuntime psdCache;
        fasticc::FileIdentityRecord psdId{};
        psdId.valid = true;
        psdId.normalizedPath = L"document.psd";
        const auto psdKey = K(L"document.psd");

        // Store high-resolution composite (1920x1080)
        psdCache.StoreCpuImage(psdKey, img1, psdId, false);
        assert(psdCache.LookupCpuImage(psdKey, psdId).image == img1);

        // Attempt to store a late FastView / smaller proxy (720x405)
        auto smallerPsd = std::make_shared<fasticc::DecodedImage>(*img1);
        smallerPsd->width = 720;
        smallerPsd->height = 405;
        smallerPsd->maximumDecodedEdge = 720;
        psdCache.StoreCpuImage(psdKey, smallerPsd, psdId, false);

        // Must NOT downgrade the existing 1920x1080 composite!
        auto cachedPsd = psdCache.LookupCpuImage(psdKey, psdId).image;
        assert(cachedPsd == img1);
        assert(cachedPsd->width == 1920 && cachedPsd->height == 1080);
    }

    // B3: RAW preview reuse authority and fail-closed validation
    {
        fasticc::FileIdentityRecord idA{};
        idA.valid = true;
        idA.normalizedPath = L"sample.arw";
        idA.fileSize = 10000;
        idA.lastWrite.dwLowDateTime = 1234;

        fasticc::FileIdentityRecord idB = idA;
        idB.lastWrite.dwLowDateTime = 5678; // Modified

        fasticc::FileIdentityRecord invalidId{};

        auto rawImg = MakeRawPreview();

        // Unknown authority: always false
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::Unknown, idA, idA, 0u, rawImg.get()));
        // LegacyShell authority: always false (fail-closed, not authoritative)
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::LegacyShell, idA, idA, 0u, rawImg.get()));
        // Validated authorities require the same identity, complete source and
        // monitor-prepared buffers, and enough decoded edge for the request.
        assert(fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 16u, rawImg.get()));
        assert(fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedLibRaw, idA, idA, 0u, rawImg.get()));
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 17u, rawImg.get()));
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idB, 0u, rawImg.get()));
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, invalidId, 0u, rawImg.get()));
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, invalidId, idA, 0u, rawImg.get()));

        auto incompleteDisplay = std::make_shared<fasticc::DecodedImage>(*rawImg);
        incompleteDisplay->displayPixels.pop_back();
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 0u, incompleteDisplay.get()));
        auto incompleteSrgb = std::make_shared<fasticc::DecodedImage>(*rawImg);
        incompleteSrgb->srgbPixels.pop_back();
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 0u, incompleteSrgb.get()));
        auto unprepared = std::make_shared<fasticc::DecodedImage>(*rawImg);
        unprepared->displayPixels.clear();
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 0u, unprepared.get()));
        unprepared->displayColor = {fasticc::ColorState::DisplayPrepared,
            fasticc::ColorEncoding::SRGB, {fasticc::ColorProfileKind::StandardSRGB, "sRGB"}};
        assert(fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 0u, unprepared.get()));
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::Unknown, idA, idA, 0u, unprepared.get()));
        unprepared->displayPixels.push_back(0u);
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 0u, unprepared.get()));
        unprepared->displayPixels.clear();
        unprepared->displayColor = {};
        assert(!fasticc::CanReuseRawPreview(
            fasticc::RawPreviewAuthority::ValidatedEmbedded, idA, idA, 0u, unprepared.get()));

        // 2. Authority follows the retained preview payload across a native
        // slot and trim; a new Unknown preview replaces the old trust.
        fasticc::ImageCacheRuntime rawCache;
        const auto rawKey = K(L"sample.arw");
        rawCache.StoreCpuImage(rawKey, rawImg, idA, false, fasticc::RawPreviewAuthority::ValidatedEmbedded);
        assert(rawCache.LookupRawPreviewAuthority(rawKey, rawImg.get()) ==
            fasticc::RawPreviewAuthority::ValidatedEmbedded);
        assert(rawCache.CanReuseRawPreview(rawKey, idA, 0u));
        assert(!rawCache.CanReuseRawPreview(rawKey, idA, 17u));
        assert(!rawCache.CanReuseRawPreview(rawKey, idB, 0u));

        // A smaller same-source RAW proxy must not replace the retained
        // ViewportReady payload or make its authority point at the wrong slot.
        auto smallerRaw = MakeRawPreview(8u, 4u);
        smallerRaw->sourceWidth = rawImg->sourceWidth;
        smallerRaw->sourceHeight = rawImg->sourceHeight;
        assert(rawCache.StoreCpuImage(
            rawKey, smallerRaw, idA, false, fasticc::RawPreviewAuthority::ValidatedEmbedded));
        assert(rawCache.LookupRawPreviewAuthority(rawKey, smallerRaw.get()) ==
            fasticc::RawPreviewAuthority::Unknown);
        assert(rawCache.LookupInteractiveDisplayProxy(rawKey, idA).image == rawImg);
        assert(rawCache.LookupRawPreviewAuthority(rawKey, rawImg.get()) ==
            fasticc::RawPreviewAuthority::ValidatedEmbedded);
        assert(rawCache.CanReuseRawPreview(rawKey, idA, 16u));

        auto rawNative = MakeRawPreview(32u, 16u);
        rawNative->fromRawPreview = false;
        rawNative->displayProxy = false;
        rawCache.StoreCpuImage(rawKey, rawNative, idA, false);
        assert(rawCache.LookupRawPreviewAuthority(rawKey, rawImg.get()) ==
            fasticc::RawPreviewAuthority::ValidatedEmbedded);
        assert(rawCache.PeekCpuImage(rawKey) == rawNative);
        // Native becoming the primary cpuCache_ slot must not make the retained
        // authoritative RAW ViewportReady proxy suddenly non-reusable.
        assert(rawCache.LookupInteractiveDisplayProxy(rawKey, idA).image == rawImg);
        assert(rawCache.CanReuseRawPreview(rawKey, idA, 16u));
        // Keep the byte limit at the retained proxy size: this exercises the
        // Native-to-Proxy downgrade without asking the whole-path pressure
        // tier to evict a sole non-current proxy.
        rawCache.TrimCpuCache(8u, fasticc::ImageCacheRuntime::ImageByteSize(rawImg));
        assert(rawCache.PeekCpuImage(rawKey) == rawImg);
        assert(rawCache.LookupRawPreviewAuthority(rawKey, rawImg.get()) ==
            fasticc::RawPreviewAuthority::ValidatedEmbedded);
        assert(rawCache.CanReuseRawPreview(rawKey, idA, 16u));

        auto unvalidatedImg = MakeRawPreview();
        rawCache.StoreCpuImage(rawKey, unvalidatedImg, idA, false, fasticc::RawPreviewAuthority::Unknown);
        assert(rawCache.LookupRawPreviewAuthority(rawKey, rawImg.get()) ==
            fasticc::RawPreviewAuthority::Unknown);
        assert(rawCache.LookupRawPreviewAuthority(rawKey, unvalidatedImg.get()) ==
            fasticc::RawPreviewAuthority::Unknown);
        assert(!rawCache.CanReuseRawPreview(rawKey, idA, 0u));

        // 3. MatchesGpuFramePayload authority enforcement
        fasticc::GpuFrameEntry rawGpuEntry{};
        rawGpuEntry.width = rawImg->width;
        rawGpuEntry.height = rawImg->height;
        rawGpuEntry.payloadBinding = rawImg;
        rawGpuEntry.displayProxy = true;
        rawGpuEntry.fromRawPreview = true;
        rawGpuEntry.sourceWidth = rawImg->sourceWidth;
        rawGpuEntry.sourceHeight = rawImg->sourceHeight;
        rawGpuEntry.maximumDecodedEdge = rawImg->maximumDecodedEdge;
        rawGpuEntry.displayPrepared = !rawImg->displayPixels.empty();

        // With Unknown authority -> rejected
        rawGpuEntry.rawPreviewAuthority = fasticc::RawPreviewAuthority::Unknown;
        assert(!fasticc::MatchesGpuFramePayload(rawGpuEntry, rawImg));

        // With LegacyShell authority -> rejected
        rawGpuEntry.rawPreviewAuthority = fasticc::RawPreviewAuthority::LegacyShell;
        assert(!fasticc::MatchesGpuFramePayload(rawGpuEntry, rawImg));

        // With ValidatedEmbedded authority -> accepted
        rawGpuEntry.rawPreviewAuthority = fasticc::RawPreviewAuthority::ValidatedEmbedded;
        assert(fasticc::MatchesGpuFramePayload(rawGpuEntry, rawImg));

        // With ValidatedLibRaw authority -> accepted
        rawGpuEntry.rawPreviewAuthority = fasticc::RawPreviewAuthority::ValidatedLibRaw;
        assert(fasticc::MatchesGpuFramePayload(rawGpuEntry, rawImg));
    }

    // C3: Resource Pressure, Two-Level Byte Trim and Viewport-Ready Neighbour Priorities
    {
        auto MakeImage = [](std::size_t bytes, bool proxy) {
            auto img = std::make_shared<fasticc::DecodedImage>();
            img->displayProxy = proxy;
            img->srgbPixels.resize(bytes / 2u);
            img->displayPixels.resize(bytes - bytes / 2u);
            return img;
        };

        // 1. All-proxy byte pressure when item count is not exceeded (fixes the old break gap)
        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(K(L"cur"), MakeImage(100u, true), identity, true);
            cache.StoreCpuImage(K(L"p1"), MakeImage(100u, true), identity, false);
            cache.StoreCpuImage(K(L"p2"), MakeImage(100u, true), identity, false);
            cache.StoreCpuImage(K(L"p3"), MakeImage(100u, true), identity, false);
            assert(cache.CpuCacheCountSnapshot() == 4u);
            assert(cache.CpuCacheBytesSnapshot() == 400u);

            // Item limit is 10 (not exceeded), but byte limit is 250
            const auto outcome = cache.TrimCpuCache(10u, 250u, fasticc::TrimPressureMode::Soft);
            assert(outcome.afterBytes <= 250u);
            assert(!outcome.OverLimit());
            assert(cache.PeekCpuImage(K(L"cur")) != nullptr); // Current image preserved
            assert(cache.CpuCacheCountSnapshot() <= 3u); // Oldest non-current proxies evicted
        }

        // 2. Native + proxy pressure: Native downgrades first; if bytes still high, non-current proxies evict
        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(K(L"cur"), MakeImage(50u, true), identity, true);

            // Storing both proxy and native for p1 and p2
            cache.StoreCpuImage(K(L"p1"), MakeImage(50u, true), identity, false);
            cache.StoreCpuImage(K(L"p1"), MakeImage(500u, false), identity, false);
            cache.StoreCpuImage(K(L"p2"), MakeImage(50u, true), identity, false);
            cache.StoreCpuImage(K(L"p2"), MakeImage(500u, false), identity, false);
            assert(cache.CpuNativeCountSnapshot() == 2u);
            assert(cache.CpuCacheBytesSnapshot() == 50u + (50u + 500u) + (50u + 500u)); // 1150u

            // Pressure drops Native first, preserving proxies
            const auto outcome1 = cache.TrimCpuCache(10u, 600u, fasticc::TrimPressureMode::Soft);
            assert(outcome1.afterBytes == 150u);
            assert(cache.CpuNativeCountSnapshot() == 0u);
            assert(cache.PeekCpuImage(K(L"p1")) != nullptr);
            assert(cache.PeekCpuImage(K(L"p2")) != nullptr);

            // Further pressure below remaining proxy bytes triggers LRU whole-path proxy eviction
            const auto outcome2 = cache.TrimCpuCache(10u, 80u, fasticc::TrimPressureMode::Soft);
            assert(outcome2.afterBytes <= 100u);
            assert(cache.PeekCpuImage(K(L"cur")) != nullptr); // Current is preserved
        }

        // 3. B1.5 Viewport Ready neighbour priority: +/-1 neighbours preserved under soft pressure
        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(K(L"cur"), MakeImage(100u, true), identity, true);
            cache.StoreCpuImage(K(L"nb1"), MakeImage(100u, true), identity, false);
            cache.StoreCpuImage(K(L"nb1"), MakeImage(400u, false), identity, false);
            cache.StoreCpuImage(K(L"dist2"), MakeImage(100u, true), identity, false);
            cache.StoreCpuImage(K(L"unprot"), MakeImage(100u, true), identity, false);

            cache.SetPrefetchProtection(K(L"cur"), {K(L"nb1")}, {K(L"dist2")});
            assert(cache.CpuCacheBytesSnapshot() == 800u);

            // Soft pressure drops native first: nb1 native dropped, nb1 proxy kept
            cache.TrimCpuCache(10u, 450u, fasticc::TrimPressureMode::Soft);
            assert(cache.CpuNativeCountSnapshot() == 0u);
            assert(cache.PeekCpuImage(K(L"nb1")) != nullptr);

            // Continued soft pressure drops unprotected and distant prefetch, but retains +/-1 neighbour
            cache.TrimCpuCache(10u, 250u, fasticc::TrimPressureMode::Soft);
            assert(cache.PeekCpuImage(K(L"unprot")) == nullptr); // unprot dropped
            assert(cache.PeekCpuImage(K(L"dist2")) == nullptr);  // distant prefetch dropped
            assert(cache.PeekCpuImage(K(L"nb1")) != nullptr);    // neighbour Viewport Ready kept!
            assert(cache.PeekCpuImage(K(L"cur")) != nullptr);

            // Hard pressure authorizes reclaiming +/-1 neighbour, but current floor remains
            const auto outcomeHard = cache.TrimCpuCache(10u, 50u, fasticc::TrimPressureMode::Hard);
            assert(cache.PeekCpuImage(K(L"nb1")) == nullptr);
            assert(cache.PeekCpuImage(K(L"cur")) != nullptr);
            assert(outcomeHard.stillOverBytes == 50u); // 100u - 50u
        }

        // 4. Direction reversal: old +2 prefetch becomes unprotected and evicts normally
        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(K(L"page2"), MakeImage(100u, true), identity, true);
            cache.StoreCpuImage(K(L"page3"), MakeImage(100u, true), identity, false);
            cache.StoreCpuImage(K(L"page4"), MakeImage(100u, true), identity, false);

            // Moving right
            cache.SetPrefetchProtection(K(L"page2"), {K(L"page3")}, {K(L"page4")});

            // Turn left: page0 and page1 become protected; page3 and page4 lose protection
            cache.SetPrefetchProtection(K(L"page2"), {K(L"page1")}, {K(L"page0")});
            cache.TrimCpuCache(10u, 150u, fasticc::TrimPressureMode::Soft);
            assert(cache.PeekCpuImage(K(L"page4")) == nullptr); // old direction +2 prefetch evicted
            assert(cache.PeekCpuImage(K(L"page2")) != nullptr); // current retained
        }

        // 5. Current oversize: does not hang, preserves current image, stillOverBytes reported, non-current Native admission restricted
        {
            fasticc::ImageCacheRuntime cache;
            cache.MaximumCacheBytes().store(300u);
            cache.StoreCpuImage(K(L"cur"), MakeImage(500u, false), identity, true);
            assert(cache.CpuCacheBytesSnapshot() == 500u);

            const auto outcome = cache.TrimCpuCache(10u, 300u, fasticc::TrimPressureMode::Soft);
            assert(outcome.afterBytes == 500u);
            assert(outcome.stillOverBytes == 200u);
            assert(cache.PeekCpuImage(K(L"cur")) != nullptr); // current not evicted

            // Non-current big native admission rejected when cache is already over budget
            const bool admitted = cache.StoreCpuImage(K(L"other"), MakeImage(400u, false), identity, false);
            assert(!admitted);
            assert(cache.PeekCpuImage(K(L"other")) == nullptr);
        }

        // 6. A sole non-current proxy is still a safe whole-path victim under
        // soft byte pressure.  The current-path floor is checked by key, not
        // by the number of entries left in the cache.
        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(K(L"only-prefetch"), MakeImage(100u, true), identity, false);
            const auto outcome = cache.TrimCpuCache(10u, 1u, fasticc::TrimPressureMode::Soft);
            assert(cache.PeekCpuImage(K(L"only-prefetch")) == nullptr);
            assert(outcome.afterBytes == 0u && outcome.stillOverBytes == 0u);
        }

        // 7. The complete bitmap left on screen has an independent protection
        // floor while the logical current cache target advances.  Once the
        // presentation is cleared, ordinary soft reclaim may evict it.
        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(K(L"old-visible"), MakeImage(100u, true), identity, true);
            cache.SetActivePresentationPath(K(L"old-visible"));
            cache.StoreCpuImage(K(L"new-target"), MakeImage(100u, true), identity, true);
            {
                const auto lease = cache.AcquireThumbnailSyncLease();
                assert(lease.IsPresentationProtected(K(L"old-visible")));
                assert(lease.IsPresentationProtected(K(L"new-target")));
                assert(!lease.IsPresentationProtected(K(L"other")));
            }
            const auto protectedOutcome = cache.TrimCpuCache(10u, 100u, fasticc::TrimPressureMode::Soft);
            assert(cache.PeekCpuImage(K(L"old-visible")) != nullptr);
            assert(cache.PeekCpuImage(K(L"new-target")) != nullptr);
            assert(protectedOutcome.stillOverBytes == 100u);
            cache.ClearActivePresentationPath();
            {
                const auto lease = cache.AcquireThumbnailSyncLease();
                assert(!lease.IsPresentationProtected(K(L"old-visible")));
                assert(lease.IsPresentationProtected(K(L"new-target")));
            }
            const auto releasedOutcome = cache.TrimCpuCache(10u, 100u, fasticc::TrimPressureMode::Soft);
            assert(cache.PeekCpuImage(K(L"old-visible")) == nullptr);
            assert(releasedOutcome.afterBytes <= 100u);
        }

        // A UI publication of the retained presentation path and a background
        // reclaim decision linearize on CacheMutex. While reclaim holds that
        // mutex, the writer cannot publish a different protected path; after
        // release, the new path is visible to the same locked projection.
        {
            fasticc::ImageCacheRuntime cache;
            const auto oldVisible = K(L"old-visible");
            const auto newVisible = K(L"new-visible");
            const auto unrelated = K(L"unrelated");
            cache.SetActivePresentationPath(oldVisible);

            std::promise<void> writerStarted;
            std::promise<void> writerFinished;
            auto started = writerStarted.get_future();
            auto finished = writerFinished.get_future();
            std::thread writer;

            {
                const auto reclaimLease = cache.AcquireThumbnailSyncLease();
                writer = std::thread([&]() {
                    writerStarted.set_value();
                    cache.SetActivePresentationPath(newVisible);
                    writerFinished.set_value();
                });
                started.wait();
                // Give the writer a bounded opportunity to reach the setter.
                // It must remain blocked until this reclaim snapshot releases
                // the runtime-owned thumbnail synchronization lease.
                assert(finished.wait_for(std::chrono::milliseconds(10)) ==
                    std::future_status::timeout);
                assert(reclaimLease.IsPresentationProtected(oldVisible));
                assert(!reclaimLease.IsPresentationProtected(newVisible));
                assert(!reclaimLease.IsPresentationProtected(unrelated));
            }

            assert(finished.wait_for(std::chrono::seconds(1)) == std::future_status::ready);
            writer.join();
            {
                const auto lease = cache.AcquireThumbnailSyncLease();
                assert(!lease.IsPresentationProtected(oldVisible));
                assert(lease.IsPresentationProtected(newVisible));
                assert(!lease.IsPresentationProtected(unrelated));
            }
        }

        // The typed lease observes epoch retirement and stop admission under
        // the same mutex used by AdvancePrefetchEpoch and worker shutdown.
        {
            fasticc::ImageCacheRuntime cache;
            const auto initialEpoch = cache.CurrentPrefetchEpoch();
            {
                const auto lease = cache.AcquireThumbnailSyncLease();
                assert(lease.IsPrefetchEpochCurrent(initialEpoch));
            }
            const auto nextEpoch = cache.AdvancePrefetchEpoch();
            {
                const auto lease = cache.AcquireThumbnailSyncLease();
                assert(!lease.IsPrefetchEpochCurrent(initialEpoch));
                assert(lease.IsPrefetchEpochCurrent(nextEpoch));
            }
            cache.RequestPrefetchWorkersStop();
            {
                const auto lease = cache.AcquireThumbnailSyncLease();
                assert(!lease.IsPrefetchEpochCurrent(nextEpoch));
            }
        }

        // 8. Admission follows the effective CPU-owner quota rather than the
        // larger total cache ceiling.  This remains a cache-local policy and
        // does not make the coordinator choose a victim.
        {
            fasticc::ImageCacheRuntime cache;
            cache.MaximumCacheBytes().store(1000u);
            cache.SetCpuAdmissionBytes(200u);
            cache.StoreCpuImage(K(L"current"), MakeImage(100u, true), identity, true);
            const bool admitted = cache.StoreCpuImage(K(L"large-native"), MakeImage(250u, false), identity, false);
            assert(!admitted);
            assert(cache.PeekCpuImage(K(L"large-native")) == nullptr);
            assert(cache.CpuAdmissionBytesSnapshot() == 200u);
        }

        // 9. A shared decoded payload retained by multiple logical aliases and
        // quality maps is charged once to this cache owner.  The owner-local
        // byte snapshot must fall when the final alias is evicted.
        {
            fasticc::ImageCacheRuntime cache;
            const auto shared = MakeImage(120u, true);
            cache.StoreCpuImage(K(L"alias-a"), shared, identity, true);
            cache.StoreCpuImage(K(L"alias-b"), shared, identity, false);
            assert(cache.CpuCacheBytesSnapshot() == 120u);
            assert(cache.OwnsCpuPayload(shared.get()));
            cache.StoreCpuImage(K(L"alias-a"), MakeImage(80u, false), identity, false);
            assert(cache.CpuCacheBytesSnapshot() == 200u);
            cache.ClearCurrentCachePath();
            cache.TrimCpuCache(10u, 120u, fasticc::TrimPressureMode::Soft);
            assert(cache.CpuCacheBytesSnapshot() == 120u);
            cache.TrimCpuCache(10u, 0u, fasticc::TrimPressureMode::Soft);
            assert(cache.CpuCacheBytesSnapshot() == 0u);
            assert(!cache.OwnsCpuPayload(shared.get()));
        }
    }

    // E5: a RAW request may be physically fulfilled by a same-stem JPG. Once
    // that source is replaced, the old producer must not reinsert either alias
    // after the UI owner retires the existing prefetch epoch. A fresh epoch may
    // populate A again, and ordinary (non-prefetch) production remains valid.
    {
        fasticc::ImageCacheRuntime cache;
        const auto rawKey = K(L"C:\\cache-tests\\capture.cr3");
        const auto jpgKey = K(L"C:\\cache-tests\\capture.jpg");

        fasticc::FileIdentityRecord rawA{};
        rawA.valid = true;
        rawA.normalizedPath = rawKey.DisplayPath();
        rawA.fileSize = 101u;
        fasticc::FileIdentityRecord jpgA{};
        jpgA.valid = true;
        jpgA.normalizedPath = jpgKey.DisplayPath();
        jpgA.fileSize = 201u;

        const std::uint64_t oldEpoch = cache.CurrentPrefetchEpoch();
        const auto oldRaw = MakeRawPreview();
        assert(cache.StoreCpuImageIfPrefetchCurrent(
            rawKey, oldRaw, rawA, oldEpoch, false,
            fasticc::RawPreviewAuthority::ValidatedEmbedded));
        assert(cache.PeekCpuImage(rawKey) == oldRaw);

        // Pause a real producer thread before its commit attempt. The owner
        // retires the epoch and invalidates both aliases, then releases the old
        // producer; its old ticket must be rejected at the cache-mutex commit.
        std::promise<void> oldProducerReady;
        std::promise<void> resumeOldProducer;
        auto oldProducerReadyEvent = oldProducerReady.get_future();
        auto resumeOldProducerEvent = resumeOldProducer.get_future();
        bool oldRawAccepted = true;
        bool oldJpgAccepted = true;
        std::thread oldProducer([&]() {
            oldProducerReady.set_value();
            resumeOldProducerEvent.wait();
            oldRawAccepted = cache.StoreCpuImageIfPrefetchCurrent(
                rawKey, MakeRawPreview(20u, 10u), rawA, oldEpoch, false,
                fasticc::RawPreviewAuthority::ValidatedEmbedded);
            auto resumedOldJpg = std::make_shared<fasticc::DecodedImage>();
            resumedOldJpg->width = 20u;
            resumedOldJpg->height = 10u;
            resumedOldJpg->srgbPixels.resize(20u * 10u * 4u, 3u);
            oldJpgAccepted = cache.StoreCpuImageIfPrefetchCurrent(
                jpgKey, resumedOldJpg, jpgA, oldEpoch, false);
        });
        oldProducerReadyEvent.wait();

        // This is the main-thread invalidation order: retire the existing
        // epoch, then erase the complete RAW/JPG alias closure.
        const std::uint64_t newEpoch = cache.AdvancePrefetchEpoch();
        assert(newEpoch != oldEpoch);
        cache.InvalidateCpuPaths([&](const fasticc::LogicalPathKey& candidate) {
            return candidate == rawKey || candidate == jpgKey;
        });
        resumeOldProducer.set_value();
        oldProducer.join();
        assert(!oldRawAccepted && !oldJpgAccepted);
        assert(cache.PeekCpuImage(rawKey) == nullptr);
        assert(cache.PeekCpuImage(jpgKey) == nullptr);

        // A -> B -> A on the same logical path is allowed after the new epoch;
        // the identity is checked independently from the cancellation fence.
        auto rawAAgain = MakeRawPreview(24u, 12u);
        auto rawAAgainIdentity = rawA;
        rawAAgainIdentity.fileSize = 303u;
        assert(cache.StoreCpuImageIfPrefetchCurrent(
            rawKey, rawAAgain, rawAAgainIdentity, newEpoch, false,
            fasticc::RawPreviewAuthority::ValidatedEmbedded));
        assert(cache.LookupCpuImage(rawKey, rawAAgainIdentity).image == rawAAgain);

        // A normal producer is not forced through the speculative epoch gate.
        auto ordinaryJpg = std::make_shared<fasticc::DecodedImage>();
        ordinaryJpg->width = 24u;
        ordinaryJpg->height = 12u;
        ordinaryJpg->srgbPixels.resize(24u * 12u * 4u, 7u);
        auto jpgB = jpgA;
        jpgB.fileSize = 404u;
        assert(cache.StoreCpuImage(jpgKey, ordinaryJpg, jpgB, false));
        assert(cache.LookupCpuImage(jpgKey, jpgB).image == ordinaryJpg);
    }

    // Normal settled N+/-1/N+/-2 hot ring must retain all 5 native GPU frames
    // when byte budget permits, avoiding a 1 ms warm-timer upload/evict cycle.
    {
        fasticc::ImageCacheRuntime hotRingCache;
        int hotRingReleased = 0;
        const auto releaseHotBitmap = [&](ID2D1Bitmap*) { ++hotRingReleased; };
        auto makeNativeGpu = [](std::uintptr_t ptr, std::uint64_t bytes) {
            fasticc::GpuFrameEntry entry{};
            entry.bitmap = reinterpret_cast<ID2D1Bitmap*>(ptr);
            entry.bytes = bytes;
            entry.nativeDetail = true;
            return entry;
        };
        hotRingCache.StoreGpuFrame(K(L"n0"), makeNativeGpu(101u, 1000u), releaseHotBitmap);
        hotRingCache.StoreGpuFrame(K(L"n+1"), makeNativeGpu(102u, 1000u), releaseHotBitmap);
        hotRingCache.StoreGpuFrame(K(L"n-1"), makeNativeGpu(103u, 1000u), releaseHotBitmap);
        hotRingCache.StoreGpuFrame(K(L"n+2"), makeNativeGpu(104u, 1000u), releaseHotBitmap);
        hotRingCache.StoreGpuFrame(K(L"n-2"), makeNativeGpu(105u, 1000u), releaseHotBitmap);
        const fasticc::GpuEvictionResult ringTrimmed = hotRingCache.TrimGpuFrames(
            100000u, 5u, false, K(L"n0"),
            [](const fasticc::LogicalPathKey&) { return false; },
            releaseHotBitmap);
        assert(ringTrimmed.removedEntries == 0u);
        assert(hotRingReleased == 0);
        assert(hotRingCache.HasNativeGpuFrame(K(L"n0")));
        assert(hotRingCache.HasNativeGpuFrame(K(L"n+1")));
        assert(hotRingCache.HasNativeGpuFrame(K(L"n-1")));
        assert(hotRingCache.HasNativeGpuFrame(K(L"n+2")));
        assert(hotRingCache.HasNativeGpuFrame(K(L"n-2")));
        hotRingCache.ClearGpuFrames(releaseHotBitmap);
        assert(hotRingReleased == 5);
    }
}
