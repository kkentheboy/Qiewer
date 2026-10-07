#pragma once

#include <cstdint>
#include <limits>

namespace fasticc {

// Single authority for turning an aspect ratio + the real Fit viewport into
// the minimum long edge needed to fill that viewport without cropping.
constexpr std::uint32_t FitViewportAspectTargetEdge(
    std::uint32_t aspectWidth,
    std::uint32_t aspectHeight,
    std::uint32_t viewportWidth,
    std::uint32_t viewportHeight) noexcept {
    if (aspectWidth == 0u || aspectHeight == 0u ||
        viewportWidth == 0u || viewportHeight == 0u) {
        return 0u;
    }
    const std::uint32_t aspectEdge =
        aspectWidth > aspectHeight ? aspectWidth : aspectHeight;
    const bool widthLimited =
        static_cast<std::uint64_t>(viewportWidth) * aspectHeight <=
        static_cast<std::uint64_t>(viewportHeight) * aspectWidth;
    const std::uint64_t numerator = widthLimited ? viewportWidth : viewportHeight;
    const std::uint64_t denominator = widthLimited ? aspectWidth : aspectHeight;
    const std::uint64_t fitted =
        (static_cast<std::uint64_t>(aspectEdge) * numerator + denominator - 1u) /
        denominator;
    const std::uint64_t maximum =
        static_cast<std::uint64_t>((std::numeric_limits<std::uint32_t>::max)());
    return static_cast<std::uint32_t>(fitted > maximum ? maximum : fitted);
}

// Raster sources additionally cap the Fit target at their native pixel edge.
// Vector callers use FitViewportAspectTargetEdge directly.
constexpr std::uint32_t FitViewportTargetEdge(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t viewportWidth,
    std::uint32_t viewportHeight) noexcept {
    if (sourceWidth == 0u || sourceHeight == 0u ||
        viewportWidth == 0u || viewportHeight == 0u) return 0u;
    const std::uint32_t sourceEdge =
        sourceWidth > sourceHeight ? sourceWidth : sourceHeight;
    const std::uint32_t fitEdge = FitViewportAspectTargetEdge(
        sourceWidth, sourceHeight, viewportWidth, viewportHeight);
    return fitEdge == 0u || fitEdge > sourceEdge ? sourceEdge : fitEdge;
}

static_assert(FitViewportTargetEdge(6000u, 4000u, 3800u, 2124u) == 3186u,
    "landscape raster Fit target must be height-limited");
static_assert(FitViewportTargetEdge(4000u, 6000u, 3800u, 2124u) == 2124u,
    "portrait raster Fit target must use the viewport short dimension");
static_assert(FitViewportTargetEdge(4000u, 6000u, 2124u, 3800u) == 3186u,
    "portrait viewport must preserve aspect-fit sizing");
static_assert(FitViewportTargetEdge(6000u, 4000u, 0u, 0u) == 0u,
    "missing Fit viewport must remain unknown for raster callers");
static_assert(FitViewportAspectTargetEdge(612u, 792u, 3800u, 2124u) == 2124u,
    "portrait vector page must use the viewport short dimension");
static_assert(FitViewportAspectTargetEdge(792u, 612u, 3800u, 2124u) == 2749u,
    "landscape vector page must use its aspect-fitted long edge");


}  // namespace fasticc
