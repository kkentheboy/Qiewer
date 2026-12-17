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

RectI ContextPopupRowRect(const ContextPopupLayout& layout, std::size_t index) noexcept {
    if (index >= layout.itemRects.size()) return {};
    const auto& rect = layout.itemRects[index];
    return {rect.left + 2, rect.top + 2, rect.right - 2, rect.bottom - 2};
}

int HitTestContextPopupItem(const ContextPopupLayout& layout, PointI point) noexcept {
    if (point.x < 0 || point.x >= layout.clientWidth ||
        point.y < 0 || point.y >= layout.contentHeight) {
        return -1;
    }
    if (layout.itemRects.size() != layout.separators.size()) return -1;

    for (std::size_t index = 0; index < layout.itemRects.size(); ++index) {
        const auto row = ContextPopupRowRect(layout, index);
        // Preserve the full-width horizontal hit band, including outer padding.
        if (point.y >= row.top && point.y < row.bottom) {
            return layout.separators[index] ? -1 : static_cast<int>(index);
        }
    }
    return -1;
}

int ClampContextPopupScroll(int contentHeight, int viewportHeight, int offset) noexcept {
    return std::clamp(offset, 0, std::max(0, contentHeight - std::max(0, viewportHeight)));
}

int RevealContextPopupItem(const ContextPopupLayout& layout, int index,
    int viewportHeight, int offset) noexcept {
    if (index >= 0 && static_cast<std::size_t>(index) < layout.itemRects.size()) {
        const auto row = ContextPopupRowRect(layout, static_cast<std::size_t>(index));
        const int top = row.top;
        const int bottom = row.bottom;
        if (top < offset) offset = top;
        else if (bottom > offset + viewportHeight) offset = bottom - viewportHeight;
    }
    return ClampContextPopupScroll(layout.contentHeight, viewportHeight, offset);
}

}  // namespace fasticc
