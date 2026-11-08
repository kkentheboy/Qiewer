#include "split_geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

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
    SplitLensCorner currentCorner) noexcept {
    SplitLensLayout result;
    constexpr std::array<SplitLensCorner, 4> kCornerPriority{
        SplitLensCorner::TopRight,
        SplitLensCorner::BottomRight,
        SplitLensCorner::TopLeft,
        SplitLensCorner::BottomLeft};
    const float viewportWidth = viewport.right - viewport.left;
    const float viewportHeight = viewport.bottom - viewport.top;
    const float outerInset = std::max(0.0f, viewportInset);
    const float availableWidth = viewportWidth - outerInset * 2.0f;
    const float availableHeight = viewportHeight - outerInset * 2.0f;
    const float safeAspect = std::isfinite(aspect) && aspect > 0.0f ? aspect : 0.66f;
    if (!std::isfinite(viewport.left) || !std::isfinite(viewport.top) ||
        !std::isfinite(viewport.right) || !std::isfinite(viewport.bottom) ||
        !std::isfinite(desiredCardWidth) || availableWidth <= 0.0f || availableHeight <= 0.0f ||
        desiredCardWidth <= 0.0f) {
        return result;
    }

    float cardWidth = std::min({desiredCardWidth, availableWidth, availableHeight / safeAspect});
    const float requestedMinimum = std::isfinite(minimumCardWidth) ? minimumCardWidth : 1.0f;
    const float minimumWidth = std::min(cardWidth, std::max(1.0f, requestedMinimum));
    if (cardWidth <= 0.0f) return result;

    const float safeEnterDistance = std::isfinite(enterDistance) ? std::max(0.0f, enterDistance) : 0.0f;
    const float safeExitDistance = std::isfinite(exitDistance)
        ? std::max(safeEnterDistance, exitDistance) : safeEnterDistance;
    const auto cardForCorner = [&](float width, SplitLensCorner corner) {
        const float height = width * safeAspect;
        const float left = viewport.left + outerInset;
        const float top = viewport.top + outerInset;
        const float right = viewport.right - outerInset;
        const float bottom = viewport.bottom - outerInset;
        switch (corner) {
        case SplitLensCorner::BottomRight:
            return SplitGeometryRectF{right - width, bottom - height, right, bottom};
        case SplitLensCorner::TopLeft:
            return SplitGeometryRectF{left, top, left + width, top + height};
        case SplitLensCorner::BottomLeft:
            return SplitGeometryRectF{left, bottom - height, left + width, bottom};
        case SplitLensCorner::TopRight:
        default:
            return SplitGeometryRectF{right - width, top, right, top + height};
        }
    };
    const auto coversTargets = [&](const SplitGeometryRectF& card, float distance) {
        const float margin = std::max(0.0f, distance);
        const auto covers = [&](SplitGeometryPointF point) {
            return point.x >= card.left - margin && point.x <= card.right + margin &&
                point.y >= card.top - margin && point.y <= card.bottom + margin;
        };
        return covers(cursor) || covers(focus);
    };
    const auto selectCorner = [&](float width) -> std::optional<SplitLensCorner> {
        const SplitGeometryRectF current = cardForCorner(width, currentCorner);
        std::size_t currentPriority = 0u;
        for (std::size_t index = 0u; index < kCornerPriority.size(); ++index) {
            if (kCornerPriority[index] == currentCorner) {
                currentPriority = index;
                break;
            }
        }
        if (!coversTargets(current, safeEnterDistance)) {
            // Return to a higher-priority position only after it clears the
            // wider exit band, preventing repeated jumps near the card edge.
            for (std::size_t index = 0u; index < currentPriority; ++index) {
                const SplitGeometryRectF candidate = cardForCorner(width, kCornerPriority[index]);
                if (!coversTargets(candidate, safeExitDistance)) return kCornerPriority[index];
            }
            return currentCorner;
        }
        // A blocked corner is left as soon as the smaller enter band is hit.
        for (const SplitLensCorner candidateCorner : kCornerPriority) {
            if (candidateCorner == currentCorner) continue;
            const SplitGeometryRectF candidate = cardForCorner(width, candidateCorner);
            if (!coversTargets(candidate, safeEnterDistance)) return candidateCorner;
        }
        return std::nullopt;
    };

    std::optional<SplitLensCorner> corner;
    constexpr int kMaximumShrinkSteps = 16;
    for (int step = 0; step <= kMaximumShrinkSteps; ++step) {
        corner = selectCorner(cardWidth);
        if (corner || cardWidth <= minimumWidth + 0.01f) break;
        cardWidth = std::max(minimumWidth, cardWidth * 0.82f);
    }
    if (!corner) return result;

    result.corner = *corner;
    result.card = cardForCorner(cardWidth, *corner);
    const float safeImageInset = std::min(std::max(0.0f, imageInset),
        std::min(cardWidth, cardWidth * safeAspect) * 0.24f);
    result.image = SplitGeometryRectF{
        result.card.left + safeImageInset,
        result.card.top + safeImageInset,
        result.card.right - safeImageInset,
        result.card.bottom - safeImageInset};
    result.valid = std::isfinite(result.card.left) && std::isfinite(result.card.top) &&
        std::isfinite(result.card.right) && std::isfinite(result.card.bottom) &&
        result.card.right > result.card.left && result.card.bottom > result.card.top &&
        result.image.right > result.image.left && result.image.bottom > result.image.top;
    return result;
}

}  // namespace fasticc
