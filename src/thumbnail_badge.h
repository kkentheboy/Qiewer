#pragma once

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <string>

namespace fasticc::thumbnail_badge {

enum class BadgeCategory {
    StaticImage,
    DynamicImage,
    Model3D,
    Pdf,
    HighDynamic,
};

struct BadgeLayout {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    int cornerRadius = 0;

    bool IsValid() const noexcept {
        return right > left && bottom > top;
    }
};

inline bool LabelEquals(const std::wstring& label, const wchar_t* value) noexcept {
    return _wcsicmp(label.c_str(), value) == 0;
}

inline bool IsModelLabel(const std::wstring& label) noexcept {
    return LabelEquals(label, L"FBX") || LabelEquals(label, L"OBJ") ||
        LabelEquals(label, L"STL") || LabelEquals(label, L"GLB") ||
        LabelEquals(label, L"GLTF") || LabelEquals(label, L"BLEND") ||
        LabelEquals(label, L"3DS") || LabelEquals(label, L"DAE") ||
        LabelEquals(label, L"PLY");
}

inline bool IsDynamicLabel(const std::wstring& label) noexcept {
    return LabelEquals(label, L"GIF") || LabelEquals(label, L"APNG") ||
        LabelEquals(label, L"WEBP");
}

inline bool IsHighDynamicLabel(const std::wstring& label) noexcept {
    return LabelEquals(label, L"EXR") || LabelEquals(label, L"HDR") ||
        LabelEquals(label, L"PIC");
}

inline BadgeCategory CategoryForLabel(const std::wstring& label) noexcept {
    if (LabelEquals(label, L"PDF")) return BadgeCategory::Pdf;
    if (IsModelLabel(label)) return BadgeCategory::Model3D;
    if (IsHighDynamicLabel(label)) return BadgeCategory::HighDynamic;
    if (IsDynamicLabel(label)) return BadgeCategory::DynamicImage;
    return BadgeCategory::StaticImage;
}

inline COLORREF ColorForLabel(const std::wstring& label) noexcept {
    switch (CategoryForLabel(label)) {
    case BadgeCategory::DynamicImage:
        return RGB(245, 166, 35);
    case BadgeCategory::Model3D:
        return RGB(75, 85, 99);
    case BadgeCategory::Pdf:
        return RGB(225, 75, 59);
    case BadgeCategory::HighDynamic:
        return RGB(33, 191, 212);
    case BadgeCategory::StaticImage:
    default:
        return RGB(47, 128, 237);
    }
}

inline int CalculateBadgeFontHeight(int bitmapWidth, int bitmapHeight) noexcept {
    if (bitmapWidth <= 0 || bitmapHeight <= 0) return 0;
    const int longEdge = std::max(bitmapWidth, bitmapHeight);
    const int shortEdge = std::min(bitmapWidth, bitmapHeight);
    if (shortEdge < 9) return shortEdge;

    // Preserve the established long-edge scale for ordinary thumbnails, then
    // cap only pathological aspect ratios against their short edge.
    const std::int64_t legacyFont =
        (static_cast<std::int64_t>(longEdge) * 23ll + 128ll) / 256ll;
    const std::int64_t shortEdgeCap = std::max<std::int64_t>(9ll, shortEdge / 4);
    const std::int64_t scaledFont =
        std::min(legacyFont, shortEdgeCap);
    return static_cast<int>(std::clamp<std::int64_t>(
        scaledFont, 9ll, shortEdge));
}

inline BadgeLayout CalculateBadgeLayout(
    int bitmapWidth,
    int bitmapHeight,
    int textWidth,
    int textHeight,
    int fontHeight) noexcept {
    BadgeLayout layout{};
    if (bitmapWidth <= 0 || bitmapHeight <= 0 || fontHeight <= 0) return layout;

    const int availableSize = std::min(bitmapWidth, bitmapHeight);
    const int margin = std::clamp(availableSize / 24, 1, std::max(1, availableSize / 4));
    const int padX = std::max(3, fontHeight / 4);
    const int padY = std::max(2, fontHeight / 6);

    const int maxWidth = std::max(1, bitmapWidth - margin * 2);
    const int maxHeight = std::max(1, bitmapHeight - margin * 2);
    const int desiredWidth = std::max(1, textWidth + padX * 2);
    const int desiredHeight = std::max(textHeight + padY * 2, fontHeight + padY * 2);
    const int width = std::min(desiredWidth, maxWidth);
    const int height = std::min(desiredHeight, maxHeight);

    layout.left = std::clamp(margin, 0, std::max(0, bitmapWidth - 1));
    layout.bottom = std::clamp(bitmapHeight - margin, 1, bitmapHeight);
    layout.right = std::min(bitmapWidth, layout.left + width);
    layout.top = std::max(0, layout.bottom - height);

    if (layout.right <= layout.left) {
        layout.left = 0;
        layout.right = bitmapWidth;
    }
    if (layout.bottom <= layout.top) {
        layout.top = 0;
        layout.bottom = bitmapHeight;
    }
    const int badgeHeight = std::max(1, layout.bottom - layout.top);
    layout.cornerRadius = std::max(2, std::min(badgeHeight / 4, availableSize / 2));
    return layout;
}

inline bool Draw(HBITMAP bitmap, const std::wstring& label) noexcept {
    if (!bitmap || label.empty()) return false;
    BITMAP details{};
    if (GetObjectW(bitmap, sizeof(details), &details) != sizeof(details) ||
        details.bmWidth <= 0 || details.bmHeight == 0) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const int bitmapWidth = static_cast<int>(details.bmWidth);
    const int bitmapHeight = std::abs(details.bmHeight);
    const int fontHeight = CalculateBadgeFontHeight(bitmapWidth, bitmapHeight);
    if (fontHeight <= 0) {
        SelectObject(dc, oldBitmap);
        DeleteDC(dc);
        return false;
    }

    HFONT font = CreateFontW(-fontHeight, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (!font) {
        SelectObject(dc, oldBitmap);
        DeleteDC(dc);
        return false;
    }
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    const COLORREF fillColor = ColorForLabel(label);
    SIZE text{};
    GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &text);

    const BadgeLayout layout = CalculateBadgeLayout(
        bitmapWidth, bitmapHeight, text.cx, text.cy, fontHeight);
    if (!layout.IsValid()) {
        SelectObject(dc, oldFont);
        SelectObject(dc, oldBitmap);
        DeleteObject(font);
        DeleteDC(dc);
        return false;
    }
    RECT badge{layout.left, layout.top, layout.right, layout.bottom};

    HBRUSH fill = CreateSolidBrush(fillColor);
    HRGN fillRegion = CreateRoundRectRgn(
        badge.left, badge.top, badge.right + 1, badge.bottom + 1,
        layout.cornerRadius * 2, layout.cornerRadius * 2);
    if (fillRegion) {
        FillRgn(dc, fillRegion, fill);
    } else {
        FillRect(dc, &badge, fill);
    }
    DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &badge,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (fillRegion && details.bmBits && details.bmBitsPixel == 32 && details.bmWidthBytes > 0) {
        auto* pixels = static_cast<BYTE*>(details.bmBits);
        for (int y = std::max(0L, badge.top); y < std::min<LONG>(bitmapHeight, badge.bottom); ++y) {
            BYTE* row = pixels + static_cast<std::size_t>(y) * details.bmWidthBytes;
            for (int x = std::max(0L, badge.left); x < std::min<LONG>(bitmapWidth, badge.right); ++x) {
                if (PtInRegion(fillRegion, x, y)) row[x * 4u + 3u] = 255u;
            }
        }
    } else if (details.bmBits && details.bmBitsPixel == 32 && details.bmWidthBytes > 0) {
        auto* pixels = static_cast<BYTE*>(details.bmBits);
        for (int y = std::max(0L, badge.top); y < std::min<LONG>(bitmapHeight, badge.bottom); ++y) {
            BYTE* row = pixels + static_cast<std::size_t>(y) * details.bmWidthBytes;
            for (int x = std::max(0L, badge.left); x < std::min<LONG>(bitmapWidth, badge.right); ++x) {
                row[x * 4u + 3u] = 255u;
            }
        }
    }
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBitmap);
    if (fillRegion) DeleteObject(fillRegion);
    DeleteObject(fill);
    DeleteObject(font);
    DeleteDC(dc);
    return true;
}

}  // namespace fasticc::thumbnail_badge
