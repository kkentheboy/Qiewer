#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace fasticc {

struct BrowseNavigationState {
    std::uint64_t lastTickMs = 0;
    int burstCount = 0;
    int lastDirection = 0;
    bool fast = false;
    bool visualBurst = false;
};

// Presentation-only state for the persistent navigation ribbon. The owning
// ViewerApp keeps this value alongside its other presentation state; this
// runtime only computes the next phase and never owns navigation/session
// lifecycle. `phase` is normalized to [0, 1), while `lastUpdateMs` is used to
// integrate elapsed time instead of deriving phase from an animation epoch.
struct NavigationRibbonPhaseState {
    double phase = 0.0;
    std::uint64_t lastUpdateMs = 0u;
    bool hasLastUpdate = false;
};

// Fit quality is measured in visible pixels, independently of source/native size.
// Dimensions are the decoder's oriented dimensions; callers swap viewport axes
// for a quarter-turn presentation. Unknown source dimensions cannot prove ready.
bool RasterViewportReady(std::uint32_t decodedWidth, std::uint32_t decodedHeight,
    std::uint32_t sourceWidth, std::uint32_t sourceHeight,
    std::uint32_t viewportWidth, std::uint32_t viewportHeight) noexcept;

bool CanStartIdleRasterNative(bool viewportReady, bool neighboursReady,
    bool navigating, bool foregroundActive, bool resourcesIdle) noexcept;

BrowseNavigationState AdvanceBrowseNavigation(
    BrowseNavigationState state,
    int direction,
    std::uint64_t nowMs,
    std::uint64_t burstWindowMs = 180u,
    bool persistentVisualBurst = false) noexcept;

enum class BrowseKeyHoldReleaseDisposition {
    DeferToArmedTapSettleTimer,
    RetireHeldFastNavigation,
    SettleDiscreteNavigationNow,
};

// Single authority for how a key-hold release transitions into settling:
// - Held fast navigation retires FastView and finalizes immediately.
// - Discrete tap bursts stay deferred only while the caller is an actual
//   WM_KEYUP before the short settle timer expires (`allowTapSettleTimerDeferral`).
// - When the settle timer itself expires after a lost WM_KEYUP, the deadline has
//   already elapsed, so discrete bursts must settle now instead of deferring to
//   the timer that just fired.
BrowseKeyHoldReleaseDisposition ResolveBrowseKeyHoldReleaseDisposition(
    bool fastNavigation,
    bool tapSettlePending,
    bool allowTapSettleTimerDeferral) noexcept;

// Start a new persistent ribbon motion epoch at phase zero. Callers should
// use this when a new held-key epoch starts after release or a direction/mode
// transition that is not part of the existing continuous motion.
NavigationRibbonPhaseState StartNavigationRibbonPhase(
    std::uint64_t nowMs) noexcept;

// Advance a persistent ribbon by a bounded monotonic time delta. A changed
// travelMs affects only future deltas, so changing speed preserves phase.
// A long pause is recorded as observed but contributes at most maxDeltaMs;
// this bounds catch-up, but does not promise that the capped delta cannot
// cross a cycle when maxDeltaMs is at least one travel period. A backwards
// clock sample contributes no motion and becomes the new baseline. Invalid
// travelMs leaves the phase unchanged.
NavigationRibbonPhaseState AdvanceNavigationRibbonPhase(
    NavigationRibbonPhaseState state,
    std::uint64_t nowMs,
    float travelMs,
    std::uint64_t maxDeltaMs = 250u) noexcept;

// Preserve the existing one-shot behavior: a discrete pass progresses from
// 0 to 1 once and never wraps, even when the persistent ribbon uses an
// accumulated phase.
float CalculateNavigationRibbonOneShotPhase(
    std::uint64_t elapsedMs,
    float travelMs) noexcept;

// Keep the established presentation semantics for direction reversal: a
// presentation phase is clamped to [0, 1] and mirrored for reverse navigation
// rather than resetting or becoming a second navigation owner. Keeping the
// upper endpoint preserves the completed one-shot state.
float ApplyNavigationRibbonDirection(float phase, int direction) noexcept;

std::size_t WrapBrowseIndex(
    std::size_t currentIndex,
    std::size_t itemCount,
    int direction) noexcept;

// Resolve the Nth candidate in one direction without wrapping. This is the
// local-folder counterpart to ExplorerNeighbourPath(): offset +2 means the
// second browsable candidate, not merely currentIndex + 2 in a mixed folder.
template<class IsCandidate>
std::optional<std::size_t> FindDirectionalCandidateIndexNoWrap(
    std::size_t currentIndex,
    std::size_t itemCount,
    int direction,
    std::size_t ordinal,
    IsCandidate&& isCandidate) {
    if (itemCount == 0u || currentIndex >= itemCount || direction == 0 || ordinal == 0u)
        return std::nullopt;

    std::size_t index = currentIndex;
    std::size_t remaining = ordinal;
    while (remaining != 0u) {
        if (direction > 0) {
            if (index + 1u >= itemCount) return std::nullopt;
            ++index;
        } else {
            if (index == 0u) return std::nullopt;
            --index;
        }
        if (isCandidate(index)) --remaining;
    }
    return index;
}

template<class IsCandidate>
std::optional<std::size_t> FindDirectionalCandidateIndexWithWrap(
    std::size_t currentIndex,
    std::size_t itemCount,
    int direction,
    std::size_t ordinal,
    IsCandidate&& isCandidate) {
    if (itemCount <= 1u || currentIndex >= itemCount || direction == 0 || ordinal == 0u)
        return std::nullopt;

    std::size_t index = currentIndex;
    std::size_t remaining = ordinal;
    const std::size_t maxSteps = itemCount * ordinal;
    for (std::size_t step = 0u; step < maxSteps && remaining != 0u; ++step) {
        index = WrapBrowseIndex(index, itemCount, direction);
        if (index == currentIndex) return std::nullopt;
        if (isCandidate(index)) --remaining;
    }
    return remaining == 0u ? std::optional<std::size_t>(index) : std::nullopt;
}

// Resolve an arbitrary number of accepted navigation steps over a filtered
// circular candidate set in O(itemCount), independent of the number of inputs.
// If currentIndex is not itself a candidate, the first step enters the nearest
// candidate in the requested direction, matching repeated WrapBrowseIndex logic.
template<class IsCandidate>
std::size_t AdvanceNavigationCandidateIndex(
    std::size_t currentIndex,
    std::size_t itemCount,
    int direction,
    std::uint64_t stepCount,
    IsCandidate&& isCandidate) {
    if (itemCount == 0u || direction == 0 || stepCount == 0u) return currentIndex;

    std::vector<std::size_t> candidates;
    candidates.reserve(itemCount);
    for (std::size_t index = 0u; index < itemCount; ++index) {
        if (isCandidate(index)) candidates.push_back(index);
    }
    if (candidates.empty()) return currentIndex;

    std::size_t rank = candidates.size();
    for (std::size_t i = 0u; i < candidates.size(); ++i) {
        if (candidates[i] == currentIndex) {
            rank = i;
            break;
        }
    }

    std::uint64_t remaining = stepCount;
    if (rank == candidates.size()) {
        std::size_t probe = currentIndex;
        for (std::size_t attempt = 0u; attempt < itemCount; ++attempt) {
            probe = WrapBrowseIndex(probe, itemCount, direction);
            for (std::size_t i = 0u; i < candidates.size(); ++i) {
                if (candidates[i] != probe) continue;
                rank = i;
                --remaining;
                break;
            }
            if (rank != candidates.size()) break;
        }
        if (rank == candidates.size() || remaining == 0u) {
            return rank == candidates.size() ? currentIndex : candidates[rank];
        }
    }

    const std::size_t count = candidates.size();
    const std::size_t offset = static_cast<std::size_t>(remaining % count);
    if (direction > 0) {
        rank = (rank + offset) % count;
    } else {
        rank = (rank + count - offset) % count;
    }
    return candidates[rank];
}

struct AdaptivePrefetchHorizon {
    std::size_t ahead = 1u;
    std::size_t behind = 1u;
};

AdaptivePrefetchHorizon CalculateHardwareAdaptivePrefetchHorizon(
    std::uint64_t totalPhysBytes,
    std::uint64_t availablePhysBytes,
    bool settled) noexcept;

std::size_t CalculateHardwareAdaptiveCpuSoftQuota(
    std::uint64_t totalPhysBytes,
    std::uint64_t availablePhysBytes) noexcept;

std::size_t CalculateAdaptiveCacheItemLimit(
    std::uint64_t totalPhysBytes) noexcept;

std::vector<int> BuildSettledWorkingSetOffsets(
    int direction,
    std::size_t ahead,
    std::size_t behind);

struct PendingNavigationIntent {
    std::uint64_t generation = 0u;
    std::uint64_t initialPathGeneration = 0u;
    std::int64_t stepDelta = 0;
    std::uint64_t acceptedCount = 0u;
    int lastDirection = 0;

    void Clear() noexcept {
        generation = 0u;
        initialPathGeneration = 0u;
        stepDelta = 0;
        acceptedCount = 0u;
        lastDirection = 0;
    }
    bool Empty() const noexcept { return acceptedCount == 0u; }
    void Add(int direction, std::uint64_t currentGeneration) noexcept {
        if (direction == 0) return;
        if (generation != currentGeneration || initialPathGeneration != 0u) {
            Clear();
            generation = currentGeneration;
        }
        const int normalized = direction < 0 ? -1 : 1;
        if (normalized > 0 && stepDelta < (std::numeric_limits<std::int64_t>::max)()) ++stepDelta;
        if (normalized < 0 && stepDelta > (std::numeric_limits<std::int64_t>::min)()) --stepDelta;
        if (acceptedCount < (std::numeric_limits<std::uint64_t>::max)()) ++acceptedCount;
        lastDirection = normalized;
    }
    void AddStartup(int direction, std::uint64_t currentInitialPathGeneration) noexcept {
        if (direction == 0 || currentInitialPathGeneration == 0u) return;
        if (generation != 0u || initialPathGeneration != currentInitialPathGeneration) {
            Clear();
            initialPathGeneration = currentInitialPathGeneration;
        }
        const int normalized = direction < 0 ? -1 : 1;
        if (normalized > 0 && stepDelta < (std::numeric_limits<std::int64_t>::max)()) ++stepDelta;
        if (normalized < 0 && stepDelta > (std::numeric_limits<std::int64_t>::min)()) --stepDelta;
        if (acceptedCount < (std::numeric_limits<std::uint64_t>::max)()) ++acceptedCount;
        lastDirection = normalized;
    }
    bool PromoteStartupToScan(
        std::uint64_t currentInitialPathGeneration,
        std::uint64_t scanGeneration) noexcept {
        if (acceptedCount == 0u || generation != 0u || currentInitialPathGeneration == 0u ||
            initialPathGeneration != currentInitialPathGeneration || scanGeneration == 0u) {
            return false;
        }
        generation = scanGeneration;
        initialPathGeneration = 0u;
        return true;
    }
};

std::size_t ReplayNavigationSteps(
    std::size_t startIndex,
    std::size_t itemCount,
    const std::vector<int>& steps) noexcept;

}  // namespace fasticc
