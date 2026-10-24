#pragma once

// Shared, logical-pixel visual grammar for embedded professional editors. This
// deliberately owns only shell chrome and common action placement; each editor
// keeps its own document controls and HWND lifetime.
#include <windows.h>
#include <initializer_list>
#include <algorithm>
#include <cmath>
#include "ui/lucide_icons.h"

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
    Undo, Redo, Menu, Exit, Save, SaveCopy, History, ChevronDown, ChevronUp, ChevronLeft, ChevronRight,
    Fit, Actual };

inline void DrawToolGlyph(HDC target, const RECT& rect, COLORREF color, ToolGlyph glyph) noexcept {
    if (glyph == ToolGlyph::Actual) {
        const int prevMode = SetBkMode(target, TRANSPARENT);
        const COLORREF prevColor = SetTextColor(target, color);
        const int fontHeight = std::clamp<int>(static_cast<int>(std::lround((rect.bottom - rect.top) * 0.44f)), 11, 16);
        HFONT hFont = CreateFontW(-fontHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ prevFont = SelectObject(target, hFont);
        RECT textRect = rect;
        DrawTextW(target, L"1:1", -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(target, prevFont);
        DeleteObject(hFont);
        SetTextColor(target, prevColor);
        SetBkMode(target, prevMode);
        return;
    }

    using qiewer::lucide::Icon;
    Icon icon{};
    switch (glyph) {
        case ToolGlyph::Optimize: icon = Icon::WandSparkles; break;
        case ToolGlyph::Color: icon = Icon::SlidersHorizontal; break;
        case ToolGlyph::Crop: icon = Icon::Crop; break;
        case ToolGlyph::Mask: icon = Icon::BanknoteX; break;
        case ToolGlyph::Annotation: icon = Icon::Stamp; break;
        case ToolGlyph::Select: icon = Icon::MousePointer2; break;
        case ToolGlyph::Text: icon = Icon::Type; break;
        case ToolGlyph::Image: icon = Icon::Image; break;
        case ToolGlyph::Transform: icon = Icon::Scan; break;
        case ToolGlyph::Batch: icon = Icon::Copy; break;
        case ToolGlyph::Cluster: icon = Icon::Shapes; break;
        case ToolGlyph::Undo: icon = Icon::Undo2; break;
        case ToolGlyph::Redo: icon = Icon::Redo2; break;
        case ToolGlyph::Menu: icon = Icon::Ellipsis; break;
        case ToolGlyph::Exit: icon = Icon::LogOut; break;
        case ToolGlyph::Save: icon = Icon::Save; break;
        case ToolGlyph::SaveCopy: icon = Icon::CopyPlus; break;
        case ToolGlyph::History: icon = Icon::RotateCcw; break;
        case ToolGlyph::ChevronDown: icon = Icon::ChevronDown; break;
        case ToolGlyph::ChevronUp: icon = Icon::ChevronUp; break;
        case ToolGlyph::ChevronLeft: icon = Icon::ChevronLeft; break;
        case ToolGlyph::ChevronRight: icon = Icon::ChevronRight; break;
        case ToolGlyph::Fit: icon = Icon::Search; break;
        default: break;
    }
    const int extent = static_cast<int>(std::lround(
        std::min(rect.right - rect.left, rect.bottom - rect.top) * kToolGlyphScale));
    const int left = (rect.left + rect.right - extent) / 2;
    const int top = (rect.top + rect.bottom - extent) / 2;
    const RECT iconRect{left, top, left + extent, top + extent};
    // The external editor shell keeps the stock Lucide stroke; the main
    // viewer toolbar uses the slightly lighter default Draw overload.
    qiewer::lucide::Draw(target, iconRect, icon, color, qiewer::lucide::kDefaultStrokeWidth);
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
