#include "browse_runtime.h"

#include <algorithm>
#include <cmath>

namespace fasticc {

bool RasterViewportReady(std::uint32_t decodedWidth, std::uint32_t decodedHeight,
    std::uint32_t sourceWidth, std::uint32_t sourceHeight,
    std::uint32_t viewportWidth, std::uint32_t viewportHeight) noexcept {
    if (!decodedWidth || !decodedHeight || !sourceWidth || !sourceHeight ||
        !viewportWidth || !viewportHeight) return false;
    const double fitScale = std::min(1.0, std::min(
        static_cast<double>(viewportWidth) / sourceWidth,
        static_cast<double>(viewportHeight) / sourceHeight));
    // JPEG's 1/2 and 1/4 IDCT paths intentionally accept at most a 10% fit
    // undershoot. Treat that result as Viewport Ready too; otherwise cache/prefetch
    // would reject the exact fast surface that the decoder deliberately selected.
    constexpr double kMinimumFitCoverage = 0.90;
    return decodedWidth + 1.0 >= std::ceil(sourceWidth * fitScale * kMinimumFitCoverage) &&
        decodedHeight + 1.0 >= std::ceil(sourceHeight * fitScale * kMinimumFitCoverage);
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
    // Cadence history is diagnostic/prefetch information only. A discrete tap
    // must stay on the normal first-frame path so a prefetched viewport/GPU frame
    // can present immediately. FastView is entered only after Windows reports a
    // real held-key autorepeat; separate manual taps never manufacture fast mode.
    state.fast = persistentVisualBurst;
    state.visualBurst = persistentVisualBurst;
    return state;
}

BrowseKeyHoldReleaseDisposition ResolveBrowseKeyHoldReleaseDisposition(
    bool fastNavigation,
    bool tapSettlePending,
    bool allowTapSettleTimerDeferral) noexcept {
    if (fastNavigation) {
        return BrowseKeyHoldReleaseDisposition::RetireHeldFastNavigation;
    }
    if (tapSettlePending && allowTapSettleTimerDeferral) {
        return BrowseKeyHoldReleaseDisposition::DeferToArmedTapSettleTimer;
    }
    return BrowseKeyHoldReleaseDisposition::SettleDiscreteNavigationNow;
}

NavigationRibbonPhaseState StartNavigationRibbonPhase(
    std::uint64_t nowMs) noexcept {
    NavigationRibbonPhaseState state{};
    state.lastUpdateMs = nowMs;
    state.hasLastUpdate = true;
    return state;
}

NavigationRibbonPhaseState AdvanceNavigationRibbonPhase(
    NavigationRibbonPhaseState state,
    std::uint64_t nowMs,
    float travelMs,
    std::uint64_t maxDeltaMs) noexcept {
    if (!state.hasLastUpdate) {
        state.lastUpdateMs = nowMs;
        state.hasLastUpdate = true;
        return state;
    }

    const std::uint64_t elapsedMs = nowMs >= state.lastUpdateMs
        ? nowMs - state.lastUpdateMs : 0u;
    // Always consume the sample, including a long pause or clock rollback, so
    // one blocked paint cannot be replayed repeatedly on later frames.
    state.lastUpdateMs = nowMs;
    if (elapsedMs == 0u || maxDeltaMs == 0u ||
        !std::isfinite(travelMs) || travelMs <= 0.0f) {
        return state;
    }

    const std::uint64_t boundedDeltaMs = std::min(elapsedMs, maxDeltaMs);
    double phase = std::isfinite(state.phase) ? state.phase : 0.0;
    phase -= std::floor(phase);
    phase += static_cast<double>(boundedDeltaMs) /
        static_cast<double>(travelMs);
    phase -= std::floor(phase);
    if (phase < 0.0) phase += 1.0;
    state.phase = phase;
    return state;
}

float CalculateNavigationRibbonOneShotPhase(
    std::uint64_t elapsedMs,
    float travelMs) noexcept {
    if (!std::isfinite(travelMs) || travelMs <= 0.0f) return 1.0f;
    return std::clamp(
        static_cast<float>(static_cast<double>(elapsedMs) /
            static_cast<double>(travelMs)),
        0.0f, 1.0f);
}

float ApplyNavigationRibbonDirection(float phase, int direction) noexcept {
    if (!std::isfinite(phase)) phase = 0.0f;
    phase = std::clamp(phase, 0.0f, 1.0f);
    return direction < 0 ? 1.0f - phase : phase;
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
    constexpr std::uint64_t kGiB = 1024ull * 1024ull * 1024ull;
    // Account for hardware/firmware memory reservations (~1-2 GiB) so 64 GiB
    // and 32 GiB systems do not drop a tier and evict warm proxies prematurely
    // while byte quotas are still well within budget.
    if (totalPhysBytes >= 60ull * kGiB) return 48u;
    if (totalPhysBytes >= 28ull * kGiB) return 32u;
    return 16u;
}

std::vector<int> BuildSettledWorkingSetOffsets(
    int direction,
    std::size_t ahead,
    std::size_t behind) {
    const int forward = direction < 0 ? -1 : 1;
    std::vector<int> offsets;
    offsets.reserve(ahead + behind);

    // Navigation is asymmetric: the next two items in the user's current
    // direction are the most likely immediate targets. Warm those before the
    // reverse hot neighbours, then alternate the remaining wider working set
    // so long settled sessions still keep useful history behind the cursor.
    const std::size_t forwardHot = std::min<std::size_t>(2u, ahead);
    for (std::size_t distance = 1u; distance <= forwardHot; ++distance) {
        offsets.push_back(forward * static_cast<int>(distance));
    }
    const std::size_t reverseHot = std::min<std::size_t>(2u, behind);
    for (std::size_t distance = 1u; distance <= reverseHot; ++distance) {
        offsets.push_back(-forward * static_cast<int>(distance));
    }

    std::size_t a = forwardHot + 1u;
    std::size_t b = reverseHot + 1u;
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
