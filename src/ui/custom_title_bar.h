#pragma once

#include <windows.h>

#include "ui_theme.h"

namespace fasticc {

enum class CaptionButton {
    None,
    Minimize,
    Maximize,
    Close,
};

struct CustomTitleBarStyle {
    static constexpr int kHeightDip = 34;
    static constexpr int kButtonWidthDip = 46;
    static constexpr int kLeftPaddingDip = 12;
    static constexpr int kIconSizeDip = 16;
    static constexpr int kIconTitleGapDip = 8;
    static constexpr int kTitleRightGapDip = 8;
    static constexpr int kTopResizeBorderDip = 5;
    static constexpr int kTitleFontSizeDip = UiTypography::compact;
    static constexpr int kGlyphSizeDip = 10;

    static constexpr UiRgb kBackground = UiPalette::kSurfacePanel;
    static constexpr UiRgb kDivider = UiPalette::kDivider;
    static constexpr UiRgb kActiveForeground = UiPalette::kTextPrimary;
    static constexpr UiRgb kInactiveForeground = UiPalette::kTextSecondary;
    static constexpr UiRgb kButtonHoverBg = UiPalette::kGroupBg;
    static constexpr UiRgb kButtonPressBg{0xDC, 0xDC, 0xE0};
    static constexpr UiRgb kCloseHoverBg{0xC4, 0x2B, 0x1C};
    static constexpr UiRgb kClosePressBg{0xB2, 0x27, 0x19};
    static constexpr UiRgb kCloseHoverForeground{0xFF, 0xFF, 0xFF};
};

// Reusable Chrome/Edge-style tall owner-drawn title bar for Win32 windows.
// Owns only presentation state, hit-test geometry, and its cached title HFONT.
class CustomTitleBar {
public:
    CustomTitleBar() = default;
    ~CustomTitleBar() noexcept;

    CustomTitleBar(const CustomTitleBar&) = delete;
    CustomTitleBar& operator=(const CustomTitleBar&) = delete;
    CustomTitleBar(CustomTitleBar&&) = delete;
    CustomTitleBar& operator=(CustomTitleBar&&) = delete;

    void ReleaseResources() noexcept;
    void SetDpi(UINT dpi) noexcept;
    void SetMetrics(int clientWidth, UINT dpi, bool fullscreen, bool maximized) noexcept;

    bool SetActive(bool active) noexcept;
    bool SetHoveredButton(CaptionButton button) noexcept;
    bool SetPressedButton(CaptionButton button) noexcept;
    bool ClearPointerState() noexcept;

    bool Active() const noexcept { return active_; }
    bool Maximized() const noexcept { return maximized_; }
    bool Fullscreen() const noexcept { return fullscreen_; }
    CaptionButton HoveredButton() const noexcept { return hoveredButton_; }
    CaptionButton PressedButton() const noexcept { return pressedButton_; }

    int HeightPx() const noexcept;
    int ResizeBorderTopPx() const noexcept;
    RECT Bounds() const noexcept;
    RECT ButtonRect(CaptionButton button) const noexcept;
    CaptionButton HitTestButton(POINT clientPt) const noexcept;

    void Paint(HDC targetDc, HWND hwnd) const;

    static int ScaleDip(int dip, UINT dpi) noexcept;

private:
    void EnsureTitleFont() const noexcept;

    int clientWidth_ = 0;
    UINT dpi_ = 96u;
    bool fullscreen_ = false;
    bool maximized_ = false;
    bool active_ = true;
    CaptionButton hoveredButton_ = CaptionButton::None;
    CaptionButton pressedButton_ = CaptionButton::None;

    RECT barRect_{};
    RECT minRect_{};
    RECT maxRect_{};
    RECT closeRect_{};

    mutable HFONT titleFont_ = nullptr;
    mutable UINT titleFontDpi_ = 0u;
};

} // namespace fasticc
