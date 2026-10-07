#pragma once

#include "region_request.h"
#include "resource_budget.h"

#include <cstddef>
#include <cstdint>

namespace fasticc::runtime {

inline constexpr double kSequenceBufferSeconds = 3.0;
inline constexpr std::size_t kMaximumCacheMegabytes = 768;
// RAW work outside the settled N±1/N±2 ViewportReady hot ring stays
// conservative. The rapid 1/1 window itself is format-neutral so direction
// reversal does not create a RAW-only miss. Native/full RAW remains
// current-target-only and is governed separately.
inline constexpr std::size_t kRawPrefetchAhead = 1;
// Normal folder browsing still uses one raster lane. Two extra raster lanes
// wake for sequence proxies and explicitly foreground thumbnail walls, allowing
// those short visible bursts to fill in parallel without making ordinary
// speculative browsing more aggressive.
inline constexpr std::size_t kSequenceRasterPrefetchWorkerCount = 3;
inline constexpr std::size_t kRawCacheMegabytes = 1024;
inline constexpr int kRawBackgroundTimeoutMs = 1800;
inline constexpr int kRawForegroundTimeoutMs = 3200;
inline constexpr int kRawForegroundTimeoutCapMs = 8000;

// Foreground RAW preview uses a bounded adaptive budget.  File bytes are a
// cheap pre-decode proxy for sensor/image complexity when RAW dimensions are
// not available without opening a vendor/LibRaw path.  Requested edge adds a
// smaller bounded allowance.  The policy never extends a worker indefinitely.
inline int SelectRawForegroundTimeoutMs(
    int configuredBaseMs,
    std::uint64_t fileBytes,
    unsigned int requestedEdge) noexcept {
    constexpr std::uint64_t kMiB = 1024ull * 1024ull;
    constexpr std::uint64_t kSizeFloor = 32ull * kMiB;
    constexpr std::uint64_t kSizeStep = 16ull * kMiB;
    constexpr std::uint64_t kMaximumSizeSteps = 6ull;
    constexpr int kPerSizeStepMs = 600;
    constexpr unsigned int kEdgeFloor = 4096u;
    constexpr unsigned int kEdgeStep = 1024u;
    constexpr unsigned int kMaximumEdgeSteps = 2u;
    constexpr int kPerEdgeStepMs = 400;

    int timeoutMs = configuredBaseMs < kRawForegroundTimeoutMs
        ? kRawForegroundTimeoutMs
        : configuredBaseMs;
    if (fileBytes > kSizeFloor) {
        std::uint64_t steps = (fileBytes - kSizeFloor + kSizeStep - 1ull) / kSizeStep;
        if (steps > kMaximumSizeSteps) steps = kMaximumSizeSteps;
        timeoutMs += static_cast<int>(steps) * kPerSizeStepMs;
    }
    if (requestedEdge > kEdgeFloor) {
        unsigned int steps = (requestedEdge - kEdgeFloor + kEdgeStep - 1u) / kEdgeStep;
        if (steps > kMaximumEdgeSteps) steps = kMaximumEdgeSteps;
        timeoutMs += static_cast<int>(steps) * kPerEdgeStepMs;
    }
    return timeoutMs > kRawForegroundTimeoutCapMs
        ? kRawForegroundTimeoutCapMs
        : timeoutMs;
}
inline constexpr int kUndoSteps = 20;

} // namespace fasticc::runtime
