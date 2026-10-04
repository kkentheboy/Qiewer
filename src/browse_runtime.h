#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fasticc {

struct BrowseNavigationState {
    std::uint64_t lastTickMs = 0;
    int burstCount = 0;
    int lastDirection = 0;
    bool fast = false;
    bool visualBurst = false;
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

std::size_t WrapBrowseIndex(
    std::size_t currentIndex,
    std::size_t itemCount,
    int direction) noexcept;

std::vector<int> BuildDirectionalPrefetchOffsets(
    int direction,
    bool fastBrowse,
    std::size_t normalAhead,
    std::size_t normalBehind,
    std::size_t fastAhead = 2u,
    std::size_t fastBehind = 1u);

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
    std::vector<int> steps;

    void Clear() noexcept {
        generation = 0u;
        steps.clear();
    }
    bool Empty() const noexcept { return steps.empty(); }
    void Add(int direction, std::uint64_t currentGeneration) {
        if (direction == 0) return;
        if (generation != currentGeneration) {
            generation = currentGeneration;
            steps.clear();
        }
        if (steps.size() < 32u) {
            steps.push_back(direction);
        }
    }
};

std::size_t ReplayNavigationSteps(
    std::size_t startIndex,
    std::size_t itemCount,
    const std::vector<int>& steps) noexcept;

}  // namespace fasticc
