#pragma once

// Shared, logical-pixel visual grammar for embedded professional editors. This
// deliberately owns only shell chrome and common action placement; each editor
// keeps its own document controls and HWND lifetime.
#include <windows.h>
#include <initializer_list>
#include <algorithm>
#include <cmath>

namespace qiewer::editorshell {

inline constexpr int kMargin = 14;
// Logical pixels; each HWND owner performs its single DPI conversion.
inline constexpr int kTopPanelHeight = 44;
inline constexpr int kRailWidth = 56;
inline constexpr int kInspectorWidth = 320;
inline constexpr int kRightPanelMinimumWidth = 286;
inline constexpr int kRightPanelMaximumWidth = 360;
inline constexpr int kBottomPanelHeight = 0;
inline constexpr int kControlHeight = 34;
inline constexpr int kInputHeight = 28;
inline constexpr int kToolButtonHeight = 40;
inline constexpr int kToolGlyphExtent = 28;
inline constexpr float kToolGlyphScale = 0.8f;
inline constexpr int kControlGap = 6;
inline constexpr int kPanelRadius = 18;
inline constexpr int kButtonRadius = 10;
inline constexpr int kBodyFontLogicalPx = 14;
inline constexpr int kPanelInset = 12;

inline constexpr COLORREF kCanvasColor = RGB(214, 214, 214);
inline constexpr COLORREF kPanelColor = RGB(246, 246, 246);
inline constexpr COLORREF kPanelBorderColor = RGB(205, 205, 205);
inline constexpr COLORREF kTextColor = RGB(42, 42, 42);
inline constexpr COLORREF kSelectedColor = RGB(232, 226, 218);

// Paint the fixed editor frame as one surface with a central opening. Padding
// belongs to controls, never between the docked left/right/footer surfaces.
inline void DrawDockedFrame(HDC dc, const RECT& client, const RECT& canvas) noexcept {
    if (!dc) return;
    const int saved = SaveDC(dc);
    if (saved == 0) return;
    ExcludeClipRect(dc, canvas.left, canvas.top, canvas.right, canvas.bottom);
    HBRUSH brush = CreateSolidBrush(kPanelColor);
    FillRect(dc, &client, brush);
    DeleteObject(brush);
    RestoreDC(dc, saved);
    HPEN pen = CreatePen(PS_SOLID, 1, kPanelBorderColor);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, canvas.left, canvas.top, nullptr);
    LineTo(dc, canvas.left, canvas.bottom);
    MoveToEx(dc, canvas.right, canvas.bottom, nullptr);
    LineTo(dc, canvas.right, canvas.top);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

inline constexpr int kHistoryHeight = 180;
inline constexpr int kHistoryHeaderHeight = 32;
inline constexpr int kHistoryDividerHeight = 6;
struct InspectorSplit { RECT upper{}, divider{}, header{}, history{}; };
inline InspectorSplit BuildInspectorSplit(const RECT& panel, int historyHeight,
    bool collapsed, float scale = 1.0f) noexcept {
    const auto px = [scale](int value) { return static_cast<int>(std::lround(value * scale)); };
    const int height = std::max(0L, panel.bottom - panel.top);
    const int header = std::min(height, px(kHistoryHeaderHeight));
    const int divider = std::min(std::max(0, height - header), px(kHistoryDividerHeight));
    const int available = std::max(0, height - header - divider);
    const int maximum = std::max(0, available - px(100));
    const int body = collapsed ? 0 : std::clamp(historyHeight, std::min(px(72), maximum), maximum);
    const LONG split = panel.bottom - header - divider - body;
    return {{panel.left, panel.top, panel.right, split},
        {panel.left, split, panel.right, split + divider},
        {panel.left, split + divider, panel.right, split + divider + header},
        {panel.left, split + divider + header, panel.right, panel.bottom}};
}

inline constexpr UINT kEntryAnimationDurationMs = 280u;
inline RECT EntryAnimatedRect(const RECT& target, const RECT& source, ULONGLONG startedAt) noexcept {
    if (!startedAt || source.right <= source.left || source.bottom <= source.top) return target;
    const double t = std::clamp(static_cast<double>(GetTickCount64() - startedAt) / kEntryAnimationDurationMs, 0.0, 1.0);
    const double eased = 1.0 - (1.0-t)*(1.0-t)*(1.0-t);
    const auto lerp = [eased](LONG a, LONG b) { return static_cast<LONG>(std::lround(a + (b-a)*eased)); };
    return {lerp(source.left,target.left), lerp(source.top,target.top),
        lerp(source.right,target.right), lerp(source.bottom,target.bottom)};
}

template<class LabelAt>
inline void DrawHistoryPane(HDC dc, const InspectorSplit& split, HFONT font,
    bool collapsed, int count, int current, int scroll, float scale, LabelAt labelAt) {
    const int saved = SaveDC(dc);
    if (!saved) return;
    const auto px = [scale](int v) { return static_cast<int>(std::lround(v*scale)); };
    SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, kTextColor);
    HPEN edge = CreatePen(PS_SOLID, 1, kPanelBorderColor); SelectObject(dc, edge);
    MoveToEx(dc, split.divider.left + px(12), split.divider.top + px(3), nullptr);
    LineTo(dc, split.divider.right - px(12), split.divider.top + px(3));
    RECT title = split.header; title.left += px(12); title.right -= px(12);
    DrawTextW(dc, collapsed ? L"历史记录  ▸" : L"历史记录  ▾", -1, &title, DT_SINGLELINE|DT_VCENTER|DT_LEFT);
    if (!collapsed) {
        IntersectClipRect(dc, split.history.left, split.history.top, split.history.right, split.history.bottom);
        for (int i=0; i<count; ++i) {
            RECT row{split.history.left + px(8), split.history.top + px(4 + i*30) - scroll,
                split.history.right - px(8), split.history.top + px(30 + i*30) - scroll};
            if (row.bottom < split.history.top || row.top > split.history.bottom) continue;
            if (i == current) {
                HBRUSH selected = CreateSolidBrush(kSelectedColor); FillRect(dc, &row, selected); DeleteObject(selected);
            }
            SetTextColor(dc, i == current ? kTextColor : RGB(108,108,108));
            row.left += px(8); const auto label = labelAt(i);
            DrawTextW(dc, label.c_str(), -1, &row, DT_SINGLELINE|DT_VCENTER|DT_LEFT|DT_END_ELLIPSIS);
        }
    }
    RestoreDC(dc, saved); DeleteObject(edge);
}

enum class ToolGlyph { Optimize, Color, Crop, Mask, Annotation, Select, Text, Image, Transform, Batch, Cluster,
    Undo, Redo, Menu, Exit, Save, History, ChevronDown, ChevronUp };

inline void DrawToolGlyph(HDC target, const RECT& rect, COLORREF color, ToolGlyph glyph) noexcept {
    // Draw at 4x and downsample onto the already-painted button. Native button
    // captions remain intact for accessibility and the existing tooltips.
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;
    if (!target || w <= 0 || h <= 0) return;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, w * 4, h * 4);
    if (!dc || !bitmap) { if (bitmap) DeleteObject(bitmap); if (dc) DeleteDC(dc); return; }
    const HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    StretchBlt(dc, 0, 0, w * 4, h * 4, target, rect.left, rect.top, w, h, SRCCOPY);
    const int extent = w < h ? w : h;
    const float size = extent * kToolGlyphScale;
    const auto x = [=](int v) { return w * 2 + static_cast<int>(std::lround(v * size / 6.0f)); };
    const auto y = [=](int v) { return h * 2 + static_cast<int>(std::lround(v * size / 6.0f)); };
    HPEN pen = CreatePen(PS_SOLID, std::max(1, static_cast<int>(std::lround((extent / 6 + 1) * kToolGlyphScale))), color);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    const auto line = [&](int a, int b, int c, int d) { MoveToEx(dc, x(a), y(b), nullptr); LineTo(dc, x(c), y(d)); };
    const auto box = [&](int a, int b, int c, int d) { Rectangle(dc, x(a), y(b), x(c), y(d)); };
    switch (glyph) {
        case ToolGlyph::Undo:
        case ToolGlyph::Redo: {
            const int d = glyph == ToolGlyph::Undo ? 1 : -1;
            line(-8*d, -1, -3*d, -6); line(-8*d, -1, -3*d, 4);
            line(-8*d, -1, 1*d, -1); line(1*d, -1, 6*d, 2); line(6*d, 2, 6*d, 8); break;
        }
        case ToolGlyph::Menu:
            for (int a : {-7, 0, 7}) Ellipse(dc, x(a-1), y(-1), x(a+1), y(1)); break;
        case ToolGlyph::Exit:
            line(-5,-8,-9,-8); line(-9,-8,-9,8); line(-9,8,-5,8);
            line(-4,0,9,0); line(9,0,4,-5); line(9,0,4,5); break;
        case ToolGlyph::Save:
            box(-8,-8,8,8); box(-4,-8,4,-2); box(-4,3,4,8); break;
        case ToolGlyph::History:
            Ellipse(dc,x(-8),y(-8),x(8),y(8)); line(0,-5,0,0); line(0,0,4,2); break;
        case ToolGlyph::ChevronDown: line(-6,-3,0,3); line(0,3,6,-3); break;
        case ToolGlyph::ChevronUp: line(-6,3,0,-3); line(0,-3,6,3); break;
        case ToolGlyph::Optimize:
            line(-8, 8, 5, -5); line(2, -9, 2, -5); line(0, -7, 4, -7);
            line(7, -2, 7, 2); line(5, 0, 9, 0); break;
        case ToolGlyph::Color:
            line(-9, -6, 9, -6); line(-9, 0, 9, 0); line(-9, 6, 9, 6);
            box(-5, -8, -2, -4); box(2, -2, 5, 2); box(-2, 4, 1, 8); break;
        case ToolGlyph::Crop:
            line(-5, -10, -5, 5); line(-5, 5, 10, 5);
            line(-10, -5, 5, -5); line(5, -5, 5, 10); break;
        case ToolGlyph::Mask:
            Ellipse(dc, x(-4), y(-8), x(4), y(0));
            line(-7, 8, -7, 5); line(-7, 5, -3, 2); line(-3, 2, 3, 2); line(3, 2, 7, 5);
            line(7, 5, 7, 8); line(-10, -10, -6, -10); line(-10, -10, -10, -6);
            line(10, 10, 6, 10); line(10, 10, 10, 6); break;
        case ToolGlyph::Annotation:
            line(-8, 8, -6, 2); line(-6, 2, 5, -9); line(5, -9, 9, -5);
            line(9, -5, -2, 6); line(-2, 6, -8, 8); line(2, -6, 6, -2); break;
        case ToolGlyph::Select:
            line(-7, -9, -7, 7); line(-7, 7, -2, 2); line(-2, 2, 2, 9);
            line(2, 9, 5, 7); line(5, 7, 1, 0); line(1, 0, 7, 0); line(7, 0, -7, -9); break;
        case ToolGlyph::Text:
            line(-8, -7, 8, -7); line(-8, -7, -8, -4); line(8, -7, 8, -4);
            line(0, -7, 0, 8); line(-4, 8, 4, 8); break;
        case ToolGlyph::Image:
            box(-9, -8, 9, 8); line(-8, 6, -2, -1); line(-2, -1, 2, 3); line(2, 3, 5, 0); line(5, 0, 8, 4);
            Ellipse(dc, x(2), y(-6), x(6), y(-2)); break;
        case ToolGlyph::Transform:
            box(-7, -7, 7, 7); for (int a : {-8, 6}) for (int b : {-8, 6}) box(a, b, a + 2, b + 2); break;
        case ToolGlyph::Batch:
            box(-5, -8, 8, 4); line(-8, -4, -8, 8); line(-8, 8, 4, 8); break;
        case ToolGlyph::Cluster:
            Ellipse(dc, x(-9), y(-7), x(1), y(3)); Ellipse(dc, x(-1), y(-7), x(9), y(3));
            Ellipse(dc, x(-5), y(0), x(5), y(10)); break;
    }
    SelectObject(dc, oldBrush); SelectObject(dc, oldPen); DeleteObject(pen);
    const int oldStretch = SetStretchBltMode(target, HALFTONE);
    StretchBlt(target, rect.left, rect.top, w, h, dc, 0, 0, w * 4, h * 4, SRCCOPY);
    SetStretchBltMode(target, oldStretch);
    SelectObject(dc, oldBitmap); DeleteObject(bitmap); DeleteDC(dc);
}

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

} // namespace qiewer::editorshell
