#pragma once

#include <cstdint>

namespace fasticc {

// Single authority for turning source aspect ratio + the real Fit viewport into
// the minimum long edge required for a bounded ViewportReady raster.
constexpr std::uint32_t FitViewportTargetEdge(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t viewportWidth,
    std::uint32_t viewportHeight) noexcept {
    if (sourceWidth == 0u || sourceHeight == 0u ||
        viewportWidth == 0u || viewportHeight == 0u) {
        return 0u;
    }
    const std::uint32_t sourceEdge =
        sourceWidth > sourceHeight ? sourceWidth : sourceHeight;
    if (sourceWidth <= viewportWidth && sourceHeight <= viewportHeight) {
        return sourceEdge;
    }
    const bool widthLimited =
        static_cast<std::uint64_t>(viewportWidth) * sourceHeight <=
        static_cast<std::uint64_t>(viewportHeight) * sourceWidth;
    const std::uint64_t numerator = widthLimited ? viewportWidth : viewportHeight;
    const std::uint64_t denominator = widthLimited ? sourceWidth : sourceHeight;
    const std::uint64_t fitted =
        (static_cast<std::uint64_t>(sourceEdge) * numerator + denominator - 1u) /
        denominator;
    return static_cast<std::uint32_t>(fitted > sourceEdge ? sourceEdge : fitted);
}

static_assert(FitViewportTargetEdge(6000u, 4000u, 3800u, 2124u) == 3186u,
    "landscape raster Fit target must be height-limited");
static_assert(FitViewportTargetEdge(4000u, 6000u, 3800u, 2124u) == 2124u,
    "portrait raster Fit target must use the viewport short dimension");
static_assert(FitViewportTargetEdge(4000u, 6000u, 2124u, 3800u) == 3186u,
    "portrait viewport must preserve aspect-fit sizing");

}  // namespace fasticc
