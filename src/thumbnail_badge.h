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
    // Explorer sizes thumbnails by their longest edge and pads the remaining
    // canvas itself. Base badges on that same edge so 2:1 HDR/EXR thumbnails
    // use the same visual scale as square and portrait formats.
    const int size = std::max(bitmapWidth, bitmapHeight);
    // Keep the baked badge scale invariant across Explorer cache buckets.
    // A fixed 29px ceiling made a 512px cached thumbnail carry the same font
    // as a native 256px thumbnail; if Explorer later displayed that cache at
    // 256px the badge shrank to roughly half size. Preserve the established
    // 256px baseline (29px) and scale upward with the actual requested bitmap.
    const std::int64_t scaledFont =
        (static_cast<std::int64_t>(size) * 20ll + 128ll) / 256ll;
    const int fontHeight = static_cast<int>(std::clamp<std::int64_t>(
        scaledFont, 10ll, std::max<std::int64_t>(10ll, size)));
    HFONT font = CreateFontW(-fontHeight, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    const COLORREF fillColor = ColorForLabel(label);
    SIZE text{};
    GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &text);
    const int padX = std::max(2, size / 56);
    const int padY = std::max(1, size / 96);
    const int margin = std::max(2, size / 24);
    const int width = text.cx + padX * 2;
    const int height = std::max(static_cast<int>(text.cy) + padY * 2, fontHeight + padY * 2);
    // Qiewer's format badge is baked into the lower-left corner.
    RECT badge{margin, bitmapHeight - margin - height,
        margin + width, bitmapHeight - margin};
    const int cornerRadius = std::max(3, height / 4);
    HBRUSH fill = CreateSolidBrush(fillColor);
    HRGN fillRegion = CreateRoundRectRgn(
        badge.left, badge.top, badge.right + 1, badge.bottom + 1,
        cornerRadius * 2, cornerRadius * 2);
    if (fillRegion) {
        FillRgn(dc, fillRegion, fill);
    } else {
        FillRect(dc, &badge, fill);
    }
    DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &badge,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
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
