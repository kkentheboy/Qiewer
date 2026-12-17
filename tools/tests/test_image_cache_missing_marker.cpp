#include "image_cache_runtime.h"

#include <cassert>

int main() {
    fasticc::ImageCacheRuntime runtime;
    const auto path = fasticc::LogicalPathKey::PresentationToken(L"missing-thumbnail.jpg");
    assert(!path.empty());

    const std::uint64_t epoch = runtime.CurrentPrefetchEpoch();
    assert(runtime.RecordPrefetchFailure(path, epoch, false, true, 0u, true));
    assert(runtime.IsPrefetchMissingForEpoch(path, epoch));
    assert(!runtime.IsPrefetchFailedForEpoch(path, epoch));

    // A subsequent accepted probe can clear the missing state without
    // conflating source disappearance with the bounded decode-failure policy.
    assert(runtime.RecordPrefetchFailure(path, epoch, false, true, 3000u, false));
    assert(!runtime.IsPrefetchMissingForEpoch(path, epoch));
    assert(runtime.RecordPrefetchFailure(path, epoch, false, true, 6000u, true));
    assert(runtime.IsPrefetchMissingForEpoch(path, epoch));

    runtime.RecordPrefetchSuccess(path, false);
    assert(!runtime.IsPrefetchMissingForEpoch(path, epoch));
    runtime.SetPrefetchMissingForEpoch(path, epoch, true);
    assert(runtime.IsPrefetchMissingForEpoch(path, epoch));
    runtime.SetPrefetchMissingForEpoch(path, epoch, false);
    assert(!runtime.IsPrefetchMissingForEpoch(path, epoch));

    const std::uint64_t retiredEpoch = runtime.AdvancePrefetchEpoch();
    assert(!runtime.IsPrefetchMissingForEpoch(path, retiredEpoch));
    runtime.SetPrefetchMissingForEpoch(path, epoch, true);
    assert(!runtime.IsPrefetchMissingForEpoch(path, retiredEpoch));
    return 0;
}
