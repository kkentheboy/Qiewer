#pragma once

#include <cstdint>
#include <vector>

namespace fasticc {

struct RectI {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct PointI {
    int x = 0;
    int y = 0;
};

struct ContextPopupLayout {
    int margin = 0;
    int contentHeight = 0;
    int clientWidth = 0;
    std::vector<bool> separators;
    // Matches ContextPopupItemRect: the row rectangle is inflated by two pixels
    // on every side for invalidation, including separator entries.
    std::vector<RectI> itemRects;
};

ContextPopupLayout BuildContextPopupLayout(
    int clientWidth,
    std::uint32_t dpi,
    bool spacious,
    const std::vector<bool>& separators);

// Mirrors ContextPopupItemAtPoint: point containment uses the uninflated row
// bands and a client rectangle [0, clientWidth) x [0, contentHeight).
int HitTestContextPopupItem(const ContextPopupLayout& layout, PointI point) noexcept;

}  // namespace fasticc
