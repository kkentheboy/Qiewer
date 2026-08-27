#pragma once

// Shared, logical-pixel visual grammar for embedded professional editors. This
// deliberately owns only shell chrome and common action placement; each editor
// keeps its own document controls and HWND lifetime.
#include <windows.h>

namespace qiewer::editorshell {

inline constexpr int kMargin = 14;
// Match the native image editor: 34 px controls inside a 44 px floating panel,
// a compact 94 px tool rail and 18 px workspace corners.
inline constexpr int kTopPanelHeight = 44;
inline constexpr int kRailWidth = 94;
inline constexpr int kRightPanelMinimumWidth = 286;
inline constexpr int kRightPanelMaximumWidth = 360;
inline constexpr int kBottomPanelHeight = 44;
inline constexpr int kControlHeight = 34;
inline constexpr int kInputHeight = 28;
inline constexpr int kToolButtonHeight = 34;
inline constexpr int kControlGap = 6;
inline constexpr int kPanelRadius = 18;
inline constexpr int kButtonRadius = 10;
inline constexpr int kBodyFontLogicalPx = 14;
inline constexpr int kPanelInset = 12;
inline constexpr int kBottomControlInsetY = (kBottomPanelHeight - kControlHeight) / 2;
inline constexpr int kActionWidth = 58;
inline constexpr int kCompactActionWidth = 52;
inline constexpr int kPrimaryActionWidth = 88;
inline constexpr int kCompactPrimaryActionWidth = 78;

inline constexpr COLORREF kCanvasColor = RGB(214, 214, 214);
inline constexpr COLORREF kPanelColor = RGB(246, 246, 246);
inline constexpr COLORREF kPanelBorderColor = RGB(205, 205, 205);
inline constexpr COLORREF kTextColor = RGB(42, 42, 42);
inline constexpr COLORREF kSelectedColor = RGB(232, 226, 218);

struct ButtonVisual {
    COLORREF background = kPanelColor;
    COLORREF text = kTextColor;
    COLORREF border = kPanelBorderColor;
    bool drawSurface = false;
    bool drawBorder = false;
};

// External editors use HWND owner-draw buttons, while the image editor owns
// the equivalent drawing in main.cpp. Keep the state palette identical here:
// normal actions merge into the panel, selected tools are solid orange, and a
// press uses the same warm neutral feedback as the image editor.
constexpr ButtonVisual ResolveButtonVisual(
    bool enabled,
    bool pressed,
    bool selected,
    bool hovered,
    bool exitAction = false) noexcept {
    ButtonVisual visual{};
    if (!enabled) {
        visual.text = RGB(190, 190, 190);
    } else if (selected) {
        visual.background = pressed ? RGB(164, 101, 45) :
            (hovered ? RGB(208, 142, 76) : RGB(190, 125, 61));
        visual.text = RGB(255, 255, 255);
        visual.border = RGB(151, 91, 39);
        visual.drawSurface = true;
    } else if (pressed) {
        visual.background = exitAction ? RGB(212, 216, 220) : RGB(232, 212, 190);
        visual.text = exitAction ? RGB(52, 56, 60) : RGB(125, 68, 20);
        visual.drawSurface = true;
    } else if (hovered) {
        visual.background = exitAction ? RGB(224, 227, 230) : RGB(241, 227, 210);
        visual.text = exitAction ? RGB(52, 56, 60) : RGB(138, 78, 28);
        visual.drawSurface = true;
    }
    return visual;
}

inline void DrawButtonFrame(
    HDC dc,
    const RECT& rect,
    int radiusPx,
    const ButtonVisual& visual) noexcept {
    if (!dc) return;
    HBRUSH panel = CreateSolidBrush(kPanelColor);
    FillRect(dc, &rect, panel);
    DeleteObject(panel);
    if (visual.drawSurface) {
        HBRUSH brush = CreateSolidBrush(visual.background);
        const HGDIOBJ oldBrush = SelectObject(dc, brush);
        const HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radiusPx, radiusPx);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    }
    if (visual.drawBorder) {
        HPEN pen = CreatePen(PS_SOLID, 1, visual.border);
        const HGDIOBJ oldPen = SelectObject(dc, pen);
        const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RECT outline = rect;
        InflateRect(&outline, -1, -1);
        RoundRect(dc, outline.left, outline.top, outline.right, outline.bottom, radiusPx, radiusPx);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }
}

enum class ActionSlot : unsigned char { Exit, Undo, Redo, FitArtboard, FitArtwork, Zoom100, Export };

struct ActionStrip {
    int exitWidth = 0;
    int undoWidth = 0;
    int redoWidth = 0;
    int fitArtboardWidth = 0;
    int fitArtworkWidth = 0;
    int zoom100Width = 0;
    int exportWidth = 0;
};

constexpr ActionStrip AiActionStrip(bool compact) noexcept {
    return compact
        ? ActionStrip{kCompactActionWidth, kCompactActionWidth, kCompactActionWidth,
              70, 70, kCompactActionWidth, kCompactPrimaryActionWidth}
        : ActionStrip{kActionWidth, kActionWidth, kActionWidth,
              80, 80, kActionWidth, kPrimaryActionWidth};
}

constexpr ActionStrip PsdActionStrip(bool compact) noexcept {
    return compact
        ? ActionStrip{kCompactActionWidth, kCompactActionWidth, kCompactActionWidth,
              0, 0, 0, kCompactPrimaryActionWidth}
        : ActionStrip{kActionWidth, kActionWidth, kActionWidth,
              0, 0, 0, kPrimaryActionWidth};
}

// Both editors name shared actions through this strip. A zero-width optional
// action is omitted without leaving an empty gap at narrow sizes.
constexpr int ActionSlotX(int startX, const ActionStrip& strip, ActionSlot slot) noexcept {
    const int widths[] = {strip.exitWidth, strip.undoWidth, strip.redoWidth,
                          strip.fitArtboardWidth, strip.fitArtworkWidth,
                          strip.zoom100Width, strip.exportWidth};
    const int target = static_cast<int>(slot);
    int x = startX;
    for (int index = 0; index < target; ++index) {
        if (widths[index] > 0) x += widths[index] + kControlGap;
    }
    return x;
}

} // namespace qiewer::editorshell
