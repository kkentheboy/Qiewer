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

}  // namespace fasticc
