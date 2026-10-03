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

}  // namespace fasticc
