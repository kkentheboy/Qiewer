#pragma once

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <climits>

// Execution-only presentation adapter. Each caller owns its button geometry,
// state, DPI and lifetime; SVG data is immutable and no drawing cache is added.
namespace qiewer::lucide {
#include "../../third_party/lucide_icons/paths.inc"

// Keep the toolbar glyphs a touch lighter than the stock Lucide 2.0-unit
// stroke. The 4x backing surface preserves the fractional change at normal
// DPI, while the fallback path rounds through the same value. Other surfaces
// can explicitly retain the stock width through kDefaultStrokeWidth.
constexpr float kDefaultStrokeWidth = 2.0f;
constexpr float kToolbarStrokeWidth = 1.8f;

inline bool Stroke(HDC dc, const RECT& rect, Icon icon, COLORREF color,
    float strokeWidth) noexcept {
    const Path path = GetPath(icon);
    const float size = static_cast<float>(std::min(rect.right - rect.left, rect.bottom - rect.top));
    if (!dc || size <= 0 || !path.commands) return false;
    const float scale = size / 24.0f;
    const float left = (rect.left + rect.right - size) * 0.5f;
    const float top = (rect.top + rect.bottom - size) * 0.5f;
    const auto point = [&](float x, float y) {
        return POINT{static_cast<LONG>(std::lround(left + x * scale)),
            static_cast<LONG>(std::lround(top + y * scale))};
    };
    LOGBRUSH brush{BS_SOLID, color, 0};
    const LONG penWidth = std::max(1L, std::lround(strokeWidth * scale));
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
        static_cast<DWORD>(penWidth), &brush, 0, nullptr);
    if (!pen) pen = CreatePen(PS_SOLID, penWidth, color);
    if (!pen) return false;
    const int saved = SaveDC(dc);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    if (!oldPen || oldPen == HGDI_ERROR) {
        if (saved > 0) RestoreDC(dc, saved);
        DeleteObject(pen);
        return false;
    }
    POINT previous{};
    bool ok = BeginPath(dc) != FALSE;
    for (unsigned i = 0; ok && i < path.count; ++i) {
        const Command& c = path.commands[i];
        switch (c.op) {
            case Op::Move:
                previous = point(c.p[0], c.p[1]);
                ok = MoveToEx(dc, previous.x, previous.y, nullptr) != FALSE;
                break;
            case Op::Line: {
                POINT end = point(c.p[0], c.p[1]);
                // Lucide uses a 0.01-unit open stroke for round-cap dots. Keep
                // that segment nonzero after integer rounding at any DPI.
                if (end.x == previous.x && end.y == previous.y) ++end.x;
                ok = LineTo(dc, end.x, end.y) != FALSE;
                previous = end;
                break;
            }
            case Op::Cubic: {
                const POINT points[] = {point(c.p[0], c.p[1]), point(c.p[2], c.p[3]), point(c.p[4], c.p[5])};
                ok = PolyBezierTo(dc, points, 3) != FALSE;
                previous = points[2];
                break;
            }
            case Op::Close: ok = CloseFigure(dc) != FALSE; break;
        }
    }
    if (ok) ok = EndPath(dc) != FALSE;
    if (ok) ok = StrokePath(dc) != FALSE;
    if (!ok) AbortPath(dc);
    SelectObject(dc, oldPen);
    if (saved > 0) RestoreDC(dc, saved);
    DeleteObject(pen);
    return ok;
}

inline bool Stroke(HDC dc, const RECT& rect, Icon icon, COLORREF color) noexcept {
    return Stroke(dc, rect, icon, color, kToolbarStrokeWidth);
}

inline void Draw(HDC target, const RECT& rect, Icon icon, COLORREF color,
    float strokeWidth = kToolbarStrokeWidth) noexcept {
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;
    if (!target || w <= 0 || h <= 0 || w > INT_MAX / 4 || h > INT_MAX / 4) return;
    // Native GDI stays independent of decoder-worker GDI+ serialization. Round
    // SVG coordinates only after scaling to this 4x surface, not at logical DPI.
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = dc ? CreateCompatibleBitmap(target, w * 4, h * 4) : nullptr;
    HGDIOBJ oldBitmap = bitmap ? SelectObject(dc, bitmap) : nullptr;
    const bool selected = oldBitmap && oldBitmap != HGDI_ERROR;
    if (selected) {
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
    }
    bool painted = false;
    if (selected && StretchBlt(dc, 0, 0, w * 4, h * 4, target, rect.left, rect.top, w, h, SRCCOPY)) {
        RECT highResolution{0, 0, w * 4, h * 4};
        const bool stroked = strokeWidth == kToolbarStrokeWidth
            ? Stroke(dc, highResolution, icon, color)
            : Stroke(dc, highResolution, icon, color, strokeWidth);
        if (stroked) {
            const int oldMode = SetStretchBltMode(target, HALFTONE);
            POINT oldOrigin{};
            const BOOL hasOrigin = SetBrushOrgEx(target, 0, 0, &oldOrigin);
            painted = StretchBlt(target, rect.left, rect.top, w, h, dc, 0, 0, w * 4, h * 4, SRCCOPY) != FALSE;
            if (hasOrigin) SetBrushOrgEx(target, oldOrigin.x, oldOrigin.y, nullptr);
            if (oldMode > 0) SetStretchBltMode(target, oldMode);
        }
    }
    if (selected) SelectObject(dc, oldBitmap);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    // Allocation/transfer failure uses exactly the same vector, with no cached
    // state or alternative icon geometry to maintain.
    if (!painted) {
        if (strokeWidth == kToolbarStrokeWidth) Stroke(target, rect, icon, color);
        else Stroke(target, rect, icon, color, strokeWidth);
    }
}
}
