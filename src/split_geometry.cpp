#include "split_geometry.h"

#include <algorithm>

namespace fasticc {

SplitGeometryPointF SplitScreenToSource(
    const SplitGeometryRectF& destination,
    SplitSourceSize source,
    SplitGeometryPointF screen) noexcept {
    if (source.width == 0u || source.height == 0u) return {};

    const float width = std::max(0.0001f, destination.right - destination.left);
    const float height = std::max(0.0001f, destination.bottom - destination.top);
    return SplitGeometryPointF{
        std::clamp((screen.x - destination.left) * static_cast<float>(source.width) / width,
            0.0f, static_cast<float>(source.width - 1u)),
        std::clamp((screen.y - destination.top) * static_cast<float>(source.height) / height,
            0.0f, static_cast<float>(source.height - 1u))};
}

SplitGeometryPointF SplitSourceToScreen(
    const SplitGeometryRectF& destination,
    SplitSourceSize source,
    SplitGeometryPointF sourcePoint) noexcept {
    if (source.width == 0u || source.height == 0u) {
        return SplitGeometryPointF{destination.left, destination.top};
    }
    return SplitGeometryPointF{
        destination.left + sourcePoint.x * (destination.right - destination.left) /
            static_cast<float>(source.width),
        destination.top + sourcePoint.y * (destination.bottom - destination.top) /
            static_cast<float>(source.height)};
}

}  // namespace fasticc
