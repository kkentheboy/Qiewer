#include "ui/custom_title_bar.h"

#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace fasticc {
namespace {

COLORREF ToColorRef(const UiRgb& color) noexcept {
    return RGB(color.r, color.g, color.b);
}

Gdiplus::Color ToGdiplusColor(const UiRgb& color, BYTE alpha = 255u) noexcept {
    return Gdiplus::Color(alpha, color.r, color.g, color.b);
}

void FillSolidRect(HDC dc, const RECT& rc, const UiRgb& color) noexcept {
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    HBRUSH brush = CreateSolidBrush(ToColorRef(color));
    if (brush) {
        FillRect(dc, &rc, brush);
        DeleteObject(brush);
    }
}

void FillLineRect(HDC dc, int left, int top, int right, int bottom, HBRUSH brush) noexcept {
    if (right <= left || bottom <= top || !brush) return;
    const RECT rc{left, top, right, bottom};
    FillRect(dc, &rc, brush);
}

void DrawRectOutline(HDC dc, int left, int top, int right, int bottom, int stroke, HBRUSH brush) noexcept {
    if (right <= left || bottom <= top || !brush) return;
    const int t = std::max(1, stroke);
    FillLineRect(dc, left, top, right, top + t, brush);
    FillLineRect(dc, left, bottom - t, right, bottom, brush);
    FillLineRect(dc, left, top + t, left + t, bottom - t, brush);
    FillLineRect(dc, right - t, top + t, right, bottom - t, brush);
}

HICON QueryWindowSmallIcon(HWND hwnd) noexcept {
    if (!hwnd) return nullptr;
    HICON icon = reinterpret_cast<HICON>(SendMessageW(hwnd, WM_GETICON, ICON_SMALL, 0));
    if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    if (!icon) icon = reinterpret_cast<HICON>(SendMessageW(hwnd, WM_GETICON, ICON_BIG, 0));
    if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    return icon;
}

std::wstring QueryWindowTitleText(HWND hwnd) {
    if (!hwnd) return {};
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return {};
    std::wstring text(static_cast<std::size_t>(length) + 1u, L'\0');
    const int copied = GetWindowTextW(hwnd, text.data(), length + 1);
    if (copied <= 0) return {};
    text.resize(static_cast<std::size_t>(copied));
    return text;
}

void DrawCaptionGlyph(
    HDC dc,
    CaptionButton button,
    const RECT& rc,
    UINT dpi,
    bool maximized,
    const UiRgb& color) noexcept {
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    const float scale = static_cast<float>(dpi) / 96.0f;
    const float penWidth = std::max(1.25f, scale * 1.1f);
    const int strokePx = std::max(1, static_cast<int>(std::lround(penWidth)));
    const int glyphSize = std::max(8, CustomTitleBar::ScaleDip(CustomTitleBarStyle::kGlyphSizeDip, dpi));
    const int left = rc.left + (w - glyphSize) / 2;
    const int top = rc.top + (h - glyphSize) / 2;
    const int right = left + glyphSize;
    const int bottom = top + glyphSize;

    if (button == CaptionButton::Minimize) {
        HBRUSH brush = CreateSolidBrush(ToColorRef(color));
        if (brush) {
            const int cy = rc.top + (h - strokePx) / 2;
            FillLineRect(dc, left, cy, right, cy + strokePx, brush);
            DeleteObject(brush);
        }
        return;
    }

    if (button == CaptionButton::Maximize) {
        HBRUSH brush = CreateSolidBrush(ToColorRef(color));
        if (brush) {
            if (maximized) {
                const int offset = std::max(2, CustomTitleBar::ScaleDip(2, dpi));
                const int frontRight = right - offset;
                const int frontTop = top + offset;
                // Back square: only exposed top and right edges so the inner
                // front square stays completely clean on every hover/press fill.
                FillLineRect(dc, left + offset, top, right, top + strokePx, brush);
                FillLineRect(dc, right - strokePx, top + strokePx, right, bottom - offset, brush);
                DrawRectOutline(dc, left, frontTop, frontRight, bottom, strokePx, brush);
            } else {
                DrawRectOutline(dc, left, top, right, bottom, strokePx, brush);
            }
            DeleteObject(brush);
        }
        return;
    }

    if (button == CaptionButton::Close) {
        Gdiplus::Graphics graphics(dc);
        if (graphics.GetLastStatus() != Gdiplus::Ok) return;
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        Gdiplus::Pen pen(ToGdiplusColor(color), penWidth);
        pen.SetStartCap(Gdiplus::LineCapFlat);
        pen.SetEndCap(Gdiplus::LineCapFlat);
        const float x0 = static_cast<float>(left) + 0.5f;
        const float y0 = static_cast<float>(top) + 0.5f;
        const float x1 = static_cast<float>(right) - 0.5f;
        const float y1 = static_cast<float>(bottom) - 0.5f;
        graphics.DrawLine(&pen, x0, y0, x1, y1);
        graphics.DrawLine(&pen, x1, y0, x0, y1);
    }
}

} // namespace

CustomTitleBar::~CustomTitleBar() noexcept {
    ReleaseResources();
}

int CustomTitleBar::ScaleDip(int dip, UINT dpi) noexcept {
    const UINT safeDpi = std::max<UINT>(96u, dpi);
    return MulDiv(dip, static_cast<int>(safeDpi), 96);
}

void CustomTitleBar::ReleaseResources() noexcept {
    if (titleFont_) {
        DeleteObject(titleFont_);
        titleFont_ = nullptr;
    }
    titleFontDpi_ = 0u;
}

void CustomTitleBar::SetDpi(UINT dpi) noexcept {
    const UINT safeDpi = std::max<UINT>(96u, dpi);
    if (dpi_ == safeDpi) return;
    dpi_ = safeDpi;
    ReleaseResources();
    SetMetrics(clientWidth_, dpi_, fullscreen_, maximized_);
}

void CustomTitleBar::SetMetrics(int clientWidth, UINT dpi, bool fullscreen, bool maximized) noexcept {
    const UINT safeDpi = std::max<UINT>(96u, dpi);
    if (dpi_ != safeDpi) {
        dpi_ = safeDpi;
        ReleaseResources();
    }
    clientWidth_ = std::max(0, clientWidth);
    fullscreen_ = fullscreen;
    maximized_ = maximized;

    if (fullscreen_ || clientWidth_ <= 0) {
        barRect_ = {};
        minRect_ = {};
        maxRect_ = {};
        closeRect_ = {};
        hoveredButton_ = CaptionButton::None;
        pressedButton_ = CaptionButton::None;
        return;
    }

    const int barH = ScaleDip(CustomTitleBarStyle::kHeightDip, dpi_);
    const int btnW = ScaleDip(CustomTitleBarStyle::kButtonWidthDip, dpi_);
    barRect_ = RECT{0, 0, clientWidth_, barH};
    closeRect_ = RECT{std::max<LONG>(0, clientWidth_ - btnW), 0, clientWidth_, barH};
    maxRect_ = RECT{std::max<LONG>(0, closeRect_.left - btnW), 0, closeRect_.left, barH};
    minRect_ = RECT{std::max<LONG>(0, maxRect_.left - btnW), 0, maxRect_.left, barH};
}

bool CustomTitleBar::SetActive(bool active) noexcept {
    if (active_ == active) return false;
    active_ = active;
    return true;
}

bool CustomTitleBar::SetHoveredButton(CaptionButton button) noexcept {
    if (hoveredButton_ == button) return false;
    hoveredButton_ = button;
    return true;
}

bool CustomTitleBar::SetPressedButton(CaptionButton button) noexcept {
    if (pressedButton_ == button) return false;
    pressedButton_ = button;
    return true;
}

bool CustomTitleBar::ClearPointerState() noexcept {
    if (hoveredButton_ == CaptionButton::None && pressedButton_ == CaptionButton::None) {
        return false;
    }
    hoveredButton_ = CaptionButton::None;
    pressedButton_ = CaptionButton::None;
    return true;
}

int CustomTitleBar::HeightPx() const noexcept {
    if (fullscreen_) return 0;
    return ScaleDip(CustomTitleBarStyle::kHeightDip, dpi_);
}

int CustomTitleBar::ResizeBorderTopPx() const noexcept {
    if (fullscreen_ || maximized_) return 0;
    return ScaleDip(CustomTitleBarStyle::kTopResizeBorderDip, dpi_);
}

RECT CustomTitleBar::Bounds() const noexcept {
    return barRect_;
}

RECT CustomTitleBar::ButtonRect(CaptionButton button) const noexcept {
    switch (button) {
        case CaptionButton::Minimize: return minRect_;
        case CaptionButton::Maximize: return maxRect_;
        case CaptionButton::Close: return closeRect_;
        case CaptionButton::None: break;
    }
    return {};
}

CaptionButton CustomTitleBar::HitTestButton(POINT clientPt) const noexcept {
    if (fullscreen_ || clientPt.y < barRect_.top || clientPt.y >= barRect_.bottom) {
        return CaptionButton::None;
    }
    if (PtInRect(&closeRect_, clientPt)) return CaptionButton::Close;
    if (PtInRect(&maxRect_, clientPt)) return CaptionButton::Maximize;
    if (PtInRect(&minRect_, clientPt)) return CaptionButton::Minimize;
    return CaptionButton::None;
}

void CustomTitleBar::EnsureTitleFont() const noexcept {
    if (titleFont_ && titleFontDpi_ == dpi_) return;
    if (titleFont_) {
        DeleteObject(titleFont_);
        titleFont_ = nullptr;
    }
    titleFont_ = CreateFontW(
        -ScaleDip(CustomTitleBarStyle::kTitleFontSizeDip, dpi_),
        0,
        0,
        0,
        FW_REGULAR,
        FALSE,
        FALSE,
        FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        UiTypography::family);
    titleFontDpi_ = dpi_;
}

void CustomTitleBar::Paint(HDC targetDc, HWND hwnd) const {
    const int height = HeightPx();
    if (!targetDc || !hwnd || fullscreen_ || clientWidth_ <= 0 || height <= 0) return;

    HDC memoryDc = CreateCompatibleDC(targetDc);
    HBITMAP buffer = memoryDc ? CreateCompatibleBitmap(targetDc, clientWidth_, height) : nullptr;
    HGDIOBJ oldBitmap = (memoryDc && buffer) ? SelectObject(memoryDc, buffer) : nullptr;
    HDC dc = (memoryDc && buffer) ? memoryDc : targetDc;

    const RECT fullRect{0, 0, clientWidth_, height};
    FillSolidRect(dc, fullRect, CustomTitleBarStyle::kBackground);

    const int contentHeight = std::max(1, height - 1);
    const UiRgb baseForeground = active_
        ? CustomTitleBarStyle::kActiveForeground
        : CustomTitleBarStyle::kInactiveForeground;

    // Caption buttons span the full bar height and sit flush at the top-right edge.
    const CaptionButton buttons[] = {
        CaptionButton::Minimize,
        CaptionButton::Maximize,
        CaptionButton::Close,
    };
    for (CaptionButton button : buttons) {
        const RECT btnRc = ButtonRect(button);
        if (btnRc.right <= btnRc.left || btnRc.bottom <= btnRc.top) continue;
        const bool anyPressed = pressedButton_ != CaptionButton::None;
        const bool isPressed = pressedButton_ == button && hoveredButton_ == button;
        const bool isHovered = hoveredButton_ == button && !anyPressed;
        UiRgb glyphColor = baseForeground;
        if (button == CaptionButton::Close) {
            if (isPressed) {
                FillSolidRect(dc, btnRc, CustomTitleBarStyle::kClosePressBg);
                glyphColor = CustomTitleBarStyle::kCloseHoverForeground;
            } else if (isHovered) {
                FillSolidRect(dc, btnRc, CustomTitleBarStyle::kCloseHoverBg);
                glyphColor = CustomTitleBarStyle::kCloseHoverForeground;
            }
        } else if (isPressed) {
            FillSolidRect(dc, btnRc, CustomTitleBarStyle::kButtonPressBg);
        } else if (isHovered) {
            FillSolidRect(dc, btnRc, CustomTitleBarStyle::kButtonHoverBg);
        }
        RECT glyphRc = btnRc;
        glyphRc.top = std::min(contentHeight, ScaleDip(4, dpi_));
        glyphRc.bottom = contentHeight;
        DrawCaptionGlyph(dc, button, glyphRc, dpi_, maximized_, glyphColor);
    }

    // Left icon + ellipsized window title.
    const int leftPad = ScaleDip(CustomTitleBarStyle::kLeftPaddingDip, dpi_);
    const int iconSize = ScaleDip(CustomTitleBarStyle::kIconSizeDip, dpi_);
    const int iconGap = ScaleDip(CustomTitleBarStyle::kIconTitleGapDip, dpi_);
    const int rightGap = ScaleDip(CustomTitleBarStyle::kTitleRightGapDip, dpi_);
    int textLeft = leftPad;
    const int titleRight = std::max(textLeft, static_cast<int>(minRect_.left) - rightGap);

    if (HICON icon = QueryWindowSmallIcon(hwnd); icon && leftPad + iconSize <= titleRight) {
        const int iconTop = (contentHeight - iconSize) / 2;
        DrawIconEx(dc, leftPad, iconTop, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
        textLeft += iconSize + iconGap;
    }

    if (textLeft < titleRight) {
        const std::wstring title = QueryWindowTitleText(hwnd);
        if (!title.empty()) {
            EnsureTitleFont();
            HGDIOBJ oldFont = titleFont_ ? SelectObject(dc, titleFont_) : nullptr;
            const int oldBkMode = SetBkMode(dc, TRANSPARENT);
            const COLORREF oldTextColor = SetTextColor(dc, ToColorRef(baseForeground));
            RECT textRc{textLeft, 0, titleRight, contentHeight};
            DrawTextW(
                dc,
                title.c_str(),
                static_cast<int>(title.size()),
                &textRc,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            SetTextColor(dc, oldTextColor);
            SetBkMode(dc, oldBkMode);
            if (oldFont) SelectObject(dc, oldFont);
        }
    }

    // 1 device-pixel bottom divider across the full width (stops cleanly beneath buttons).
    const RECT dividerRc{0, height - 1, clientWidth_, height};
    FillSolidRect(dc, dividerRc, CustomTitleBarStyle::kDivider);

    if (memoryDc && buffer) {
        BitBlt(targetDc, 0, 0, clientWidth_, height, memoryDc, 0, 0, SRCCOPY);
        SelectObject(memoryDc, oldBitmap);
        DeleteObject(buffer);
        DeleteDC(memoryDc);
    } else {
        if (buffer) DeleteObject(buffer);
        if (memoryDc) DeleteDC(memoryDc);
    }
}

} // namespace fasticc
