#include "context_popup_layout.h"

#include <algorithm>
#include <cstdint>

namespace fasticc {
namespace {

int MulDivForDpi(int value, std::uint32_t dpi) noexcept {
    const std::uint32_t clampedDpi = std::max<std::uint32_t>(96u, dpi);
    // Win32 MulDiv rounds to the nearest integer for positive operands.
    return static_cast<int>((static_cast<std::int64_t>(value) * clampedDpi + 48) / 96);
}

}  // namespace

ContextPopupLayout BuildContextPopupLayout(
    int clientWidth,
    std::uint32_t dpi,
    bool spacious,
    const std::vector<bool>& separators) {
    ContextPopupLayout layout;
    layout.clientWidth = clientWidth;
    layout.separators = separators;
    layout.margin = MulDivForDpi(spacious ? 8 : 4, dpi);
    const int rowHeight = MulDivForDpi(spacious ? 38 : 29, dpi);
    const int separatorHeight = MulDivForDpi(spacious ? 12 : 9, dpi);
    layout.contentHeight = layout.margin * 2;
    layout.itemRects.reserve(separators.size());

    int top = layout.margin;
    for (const bool separator : separators) {
        const int height = separator ? separatorHeight : rowHeight;
        // ContextPopupItemRect builds this raw row then calls InflateRect(..., 2, 2).
        layout.itemRects.push_back(RectI{
            layout.margin - 2, top - 2, clientWidth - layout.margin + 2, top + height + 2});
        top += height;
        layout.contentHeight += height;
    }
    return layout;
}

int HitTestContextPopupItem(const ContextPopupLayout& layout, PointI point) noexcept {
    if (point.x < 0 || point.x >= layout.clientWidth ||
        point.y < 0 || point.y >= layout.contentHeight) {
        return -1;
    }
    if (layout.itemRects.size() != layout.separators.size()) return -1;

    int top = layout.margin;
    for (std::size_t index = 0; index < layout.itemRects.size(); ++index) {
        // Recover the original uninflated band from the ContextPopupItemRect
        // invalidation rectangle; it preserves the current Win32 row geometry.
        const int bottom = layout.itemRects[index].bottom - 2;
        if (point.y >= top && point.y < bottom) {
            return layout.separators[index] ? -1 : static_cast<int>(index);
        }
        top = bottom;
    }
    return -1;
}

}  // namespace fasticc
