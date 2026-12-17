#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace fasticc {

// Clamp a transient outline/seam to the current reveal geometry. At the
// beginning/end of an animation a nominal 2-DIP stroke can exceed the slot.
template <class Rect>
float BoundedOverlayStroke(const Rect& rect, float requested) noexcept {
    return std::max(0.0f, std::min({requested, rect.right - rect.left, rect.bottom - rect.top}));
}

// Drag ghosts use the bitmap aspect within the existing cursor-centred box;
// this does not change their pointer position, size limit or hit-test.
template <class Rect>
Rect FitCenteredOverlay(const Rect& bounds, float sourceWidth, float sourceHeight) noexcept {
    const float w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    if (w <= 0.0f || h <= 0.0f || sourceWidth <= 0.0f || sourceHeight <= 0.0f) return {};
    const float scale = std::min(w / sourceWidth, h / sourceHeight);
    const float dw = sourceWidth * scale, dh = sourceHeight * scale;
    const float x = bounds.left + (w - dw) * 0.5f, y = bounds.top + (h - dh) * 0.5f;
    return Rect{x, y, x + dw, y + dh};
}

template <class Rect>
bool SameOverlayExtent(const Rect& before, const Rect& after) noexcept {
    return after.right > after.left && after.bottom > after.top &&
        std::abs((before.right - before.left) - (after.right - after.left)) <= 0.01f &&
        std::abs((before.bottom - before.top) - (after.bottom - after.top)) <= 0.01f;
}

// Stateless presentation geometry. Keep the requested anchor if it fits;
// otherwise prefer vertical displacement, with a lateral fallback. The owner
// retains its original size whenever it fits. A too-large presentation rectangle
// is bounded to the available area; compound hit-tested callers must reflow or
// omit their optional card rather than translating an unbounded rectangle.
// Never resize image content.
template <class Rect, std::size_t N>
Rect PlaceOverlay(Rect desired, const Rect& bounds,
                  const std::array<Rect, N>& obstacles, float gap) noexcept {
    const auto hasArea = [](const Rect& r) { return r.right > r.left && r.bottom > r.top; };
    if (!hasArea(bounds)) return {};
    if (!hasArea(desired)) return {};
    const float width = std::min(desired.right - desired.left, bounds.right - bounds.left);
    const float height = std::min(desired.bottom - desired.top, bounds.bottom - bounds.top);
    const float maxX = bounds.right - width, maxY = bounds.bottom - height;
    const float anchorX = std::clamp(desired.left, bounds.left, maxX);
    const float anchorY = std::clamp(desired.top, bounds.top, maxY);
    gap = std::max(0.0f, gap);
    const Rect anchored{anchorX, anchorY, anchorX + width, anchorY + height};
    const bool anchorClear = std::none_of(obstacles.begin(), obstacles.end(), [&](const Rect& o) {
        return hasArea(o) && anchored.right > o.left - gap && anchored.left < o.right + gap &&
            anchored.bottom > o.top - gap && anchored.top < o.bottom + gap;
    });
    if (anchorClear) return anchored;
    std::array<float, 2 * N + 3> xs{}, ys{};
    std::size_t nx = 0, ny = 0;
    xs[nx++] = anchorX; xs[nx++] = bounds.left; xs[nx++] = maxX;
    ys[ny++] = anchorY; ys[ny++] = bounds.top; ys[ny++] = maxY;
    for (const auto& o : obstacles) {
        if (!hasArea(o)) continue;
        xs[nx++] = std::clamp(o.left - gap - width, bounds.left, maxX);
        xs[nx++] = std::clamp(o.right + gap, bounds.left, maxX);
        ys[ny++] = std::clamp(o.top - gap - height, bounds.top, maxY);
        ys[ny++] = std::clamp(o.bottom + gap, bounds.top, maxY);
    }
    Rect best{anchorX, anchorY, anchorX + width, anchorY + height};
    float bestOverlap = std::numeric_limits<float>::infinity();
    float bestCost = std::numeric_limits<float>::infinity();
    // Candidate edge coordinates are sufficient to find a free rectangle when
    // one exists among these axis-aligned obstacles. In cramped layouts choose
    // the smallest overlap, not an off-screen or disappearing status card.
    for (std::size_t ix = 0; ix < nx; ++ix) for (std::size_t iy = 0; iy < ny; ++iy) {
        const Rect r{xs[ix], ys[iy], xs[ix] + width, ys[iy] + height};
        float overlap = 0.0f;
        for (const auto& o : obstacles) {
            if (!hasArea(o)) continue;
            overlap += std::max(0.0f, std::min(r.right, o.right + gap) - std::max(r.left, o.left - gap)) *
                std::max(0.0f, std::min(r.bottom, o.bottom + gap) - std::max(r.top, o.top - gap));
        }
        const float cost = 2.0f * std::abs(r.left - anchorX) + std::abs(r.top - anchorY);
        if (overlap < bestOverlap || (overlap == bestOverlap && cost < bestCost)) {
            best = r; bestOverlap = overlap; bestCost = cost;
        }
    }
    return best;
}

} // namespace fasticc
