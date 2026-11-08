#pragma once

#include <cstdint>

namespace fasticc {

struct SplitGeometryRectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

struct SplitGeometryPointF {
    float x = 0.0f;
    float y = 0.0f;
};

struct SplitSourceSize {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

enum class SplitLensCorner : std::uint8_t {
    TopRight,
    BottomRight,
    TopLeft,
    BottomLeft
};

struct SplitLensLayout {
    SplitLensCorner corner = SplitLensCorner::TopRight;
    SplitGeometryRectF card{};
    SplitGeometryRectF image{};
    bool valid = false;
};

// Platform-neutral equivalent of ViewerApp::SplitScreenToSource. Coordinates
// clamp to the final valid source pixel, matching split_ui.inc semantics.
SplitGeometryPointF SplitScreenToSource(
    const SplitGeometryRectF& destination,
    SplitSourceSize source,
    SplitGeometryPointF screen) noexcept;

// Platform-neutral equivalent of ViewerApp::SplitSourceToScreen. Source pixel
// coordinates retain the original width/height denominator used by split_ui.inc.
SplitGeometryPointF SplitSourceToScreen(
    const SplitGeometryRectF& destination,
    SplitSourceSize source,
    SplitGeometryPointF sourcePoint) noexcept;

// Places the Split cut lens inside its viewport, moving it away from the
// pointer and sampled cut point. The current corner is retained until the
// exit distance is clear; a blocked corner is left at the smaller enter
// distance. Narrow or obstructed layouts shrink before accepting overlap.
SplitLensLayout PlaceSplitLensCard(
    const SplitGeometryRectF& viewport,
    SplitGeometryPointF cursor,
    SplitGeometryPointF focus,
    float desiredCardWidth,
    float aspect,
    float minimumCardWidth,
    float viewportInset,
    float imageInset,
    float enterDistance,
    float exitDistance,
    SplitLensCorner currentCorner) noexcept;

}  // namespace fasticc
