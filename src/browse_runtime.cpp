#include "browse_runtime.h"

#include <algorithm>
#include <cmath>

namespace fasticc {

bool RasterViewportReady(std::uint32_t decodedWidth, std::uint32_t decodedHeight,
    std::uint32_t sourceWidth, std::uint32_t sourceHeight,
    std::uint32_t viewportWidth, std::uint32_t viewportHeight) noexcept {
    if (!decodedWidth || !decodedHeight || !sourceWidth || !sourceHeight ||
        !viewportWidth || !viewportHeight) return false;
    const double scale = std::min(1.0, std::min(
        static_cast<double>(viewportWidth) / sourceWidth,
        static_cast<double>(viewportHeight) / sourceHeight) * 1.25);
    // A single pixel rounding tolerance matches bounded-decoder dimension rounding.
    return decodedWidth + 1.0 >= std::ceil(sourceWidth * scale) &&
        decodedHeight + 1.0 >= std::ceil(sourceHeight * scale);
}

bool CanStartIdleRasterNative(bool viewportReady, bool neighboursReady,
    bool navigating, bool foregroundActive, bool resourcesIdle) noexcept {
    return viewportReady && neighboursReady && !navigating && !foregroundActive && resourcesIdle;
}

BrowseNavigationState AdvanceBrowseNavigation(
    BrowseNavigationState state,
    int direction,
    std::uint64_t nowMs,
    std::uint64_t burstWindowMs,
    bool persistentVisualBurst) noexcept {
    if (direction == 0) {
        state.fast = false;
        state.visualBurst = false;
        state.burstCount = 0;
        return state;
    }
    const int normalizedDirection = direction < 0 ? -1 : 1;
    const bool insideWindow = state.lastTickMs != 0u && nowMs >= state.lastTickMs &&
        nowMs - state.lastTickMs <= burstWindowMs;
    if (insideWindow) {
        state.burstCount = std::min(state.burstCount + 1, 32);
    } else {
        state.burstCount = 1;
    }
    state.lastTickMs = nowMs;
    state.lastDirection = normalizedDirection;
    // Every accepted image navigation enters the bounded fast-preview lane.
    // burstCount is still useful for direction/prefetch heuristics, but making
    // the first hop wait for the normal foreground decoder creates a visible
    // hole when a user starts a rapid tap sequence: the first request is
    // cancelled by the second before any frame can be presented.  The settle
    // timer promotes the final 720px proxy after navigation stops.
    state.fast = state.burstCount >= 1;
    // Cadence and persistent visuals are intentionally separate. Nearby manual
    // taps still use the fast-preview lane and burstCount for scheduling, but a
    // looping ribbon is only entered after the OS reports a real key-repeat for
    // a physically held navigation key.
    state.visualBurst = persistentVisualBurst;
    return state;
}

std::size_t WrapBrowseIndex(
    std::size_t currentIndex,
    std::size_t itemCount,
    int direction) noexcept {
    if (itemCount == 0u) return 0u;
    currentIndex %= itemCount;
    if (direction < 0) {
        return currentIndex == 0u ? itemCount - 1u : currentIndex - 1u;
    }
    if (direction > 0) {
        return currentIndex + 1u < itemCount ? currentIndex + 1u : 0u;
    }
    return currentIndex;
}

std::vector<int> BuildDirectionalPrefetchOffsets(
    int direction,
    bool fastBrowse,
    std::size_t normalAhead,
    std::size_t normalBehind,
    std::size_t fastAhead,
    std::size_t fastBehind) {
    const int forward = direction < 0 ? -1 : 1;
    const std::size_t ahead = fastBrowse ? fastAhead : normalAhead;
    const std::size_t behind = fastBrowse ? fastBehind : normalBehind;
    std::vector<int> offsets;
    offsets.reserve(ahead + behind);
    if (ahead) offsets.push_back(forward);
    if (behind) offsets.push_back(-forward);
    for (std::size_t i = 2; i <= ahead; ++i) offsets.push_back(forward * static_cast<int>(i));
    for (std::size_t i = 2; i <= behind; ++i) offsets.push_back(-forward * static_cast<int>(i));
    return offsets;
}

AdaptivePrefetchHorizon CalculateHardwareAdaptivePrefetchHorizon(
    std::uint64_t totalPhysBytes,
    std::uint64_t availablePhysBytes,
    bool settled) noexcept {
    AdaptivePrefetchHorizon horizon{};
    if (!settled) {
        horizon.ahead = 1u;
        horizon.behind = 1u;
        return horizon;
    }
    const std::uint64_t totalPhysGiB = totalPhysBytes / (1024ull * 1024ull * 1024ull);
    std::size_t baseAhead = std::clamp<std::size_t>(
        static_cast<std::size_t>(totalPhysGiB / 8ull), 2u, 12u);
    std::size_t baseBehind = std::max<std::size_t>(1u, baseAhead / 2u);

    constexpr std::uint64_t kGiB = 1024ull * 1024ull * 1024ull;
    if (availablePhysBytes < 1ull * kGiB) {
        baseAhead = 1u;
        baseBehind = 1u;
    } else if (availablePhysBytes < 2ull * kGiB) {
        baseAhead = std::min<std::size_t>(baseAhead, 2u);
        baseBehind = 1u;
    } else if (availablePhysBytes < 4ull * kGiB && baseAhead > 4u) {
        baseAhead = 4u;
        baseBehind = 2u;
    }

    horizon.ahead = baseAhead;
    horizon.behind = baseBehind;
    return horizon;
}

std::size_t CalculateHardwareAdaptiveCpuSoftQuota(
    std::uint64_t totalPhysBytes,
    std::uint64_t availablePhysBytes) noexcept {
    constexpr std::uint64_t kMiB = 1024ull * 1024ull;
    constexpr std::uint64_t minQuota = 384ull * kMiB;
    constexpr std::uint64_t maxQuota = 2048ull * kMiB;

    const std::uint64_t totalShare = totalPhysBytes / 32ull;
    const std::uint64_t availShare = availablePhysBytes / 8ull;
    const std::uint64_t target = std::min(totalShare, availShare);
    return static_cast<std::size_t>(std::clamp(target, minQuota, maxQuota));
}

std::size_t CalculateAdaptiveCacheItemLimit(
    std::uint64_t totalPhysBytes) noexcept {
    const std::uint64_t totalPhysGiB = totalPhysBytes / (1024ull * 1024ull * 1024ull);
    if (totalPhysGiB >= 64ull) return 32u;
    if (totalPhysGiB >= 32ull) return 24u;
    return 16u;
}

std::vector<int> BuildSettledWorkingSetOffsets(
    int direction,
    std::size_t ahead,
    std::size_t behind) {
    const int forward = direction < 0 ? -1 : 1;
    std::vector<int> offsets;
    offsets.reserve(ahead + behind);

    std::size_t a = 1u;
    std::size_t b = 1u;
    while (a <= ahead || b <= behind) {
        if (a <= ahead) {
            offsets.push_back(forward * static_cast<int>(a));
            ++a;
        }
        if (b <= behind) {
            offsets.push_back(-forward * static_cast<int>(b));
            ++b;
        }
    }
    return offsets;
}

std::size_t ReplayNavigationSteps(
    std::size_t startIndex,
    std::size_t itemCount,
    const std::vector<int>& steps) noexcept {
    if (itemCount == 0u) return 0u;
    std::size_t current = startIndex % itemCount;
    for (int step : steps) {
        current = WrapBrowseIndex(current, itemCount, step);
    }
    return current;
}

}  // namespace fasticc
