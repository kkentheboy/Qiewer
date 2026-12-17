#pragma once

#include <d2d1.h>
#include "../ui_theme.h"

namespace fasticc {
// Shared notification glyph only. No window, timer, or notification ownership.
inline void DrawToastStatusGlyph(ID2D1RenderTarget* target, ID2D1Brush* brush,
    UiToastKind kind, D2D1_POINT_2F center, float extent) noexcept {
    if (!target || !brush || extent <= 0.0f) return;
    const float u = extent / 16.0f;
    const auto pt = [&](float x, float y) { return D2D1::Point2F(center.x + x*u, center.y + y*u); };
    const auto line = [&](float x1, float y1, float x2, float y2) {
        target->DrawLine(pt(x1, y1), pt(x2, y2), brush, 1.5f*u);
    };
    target->DrawEllipse(D2D1::Ellipse(center, 7.0f*u, 7.0f*u), brush, 1.3f*u);
    switch (kind) {
        case UiToastKind::ActionSuccess:
            line(-3.5f, 0, -1.0f, 2.5f); line(-1.0f, 2.5f, 3.8f, -3.0f); break;
        case UiToastKind::Undoable:
            line(-4, -1, -1, -4); line(-4, -1, -1, 2); line(-4, -1, 2, -1);
            line(2, -1, 3.5f, 0.5f); line(3.5f, 0.5f, 3.5f, 3); break;
        case UiToastKind::WarningOrError:
            line(0, -4, 0, 1); target->FillEllipse(D2D1::Ellipse(pt(0, 3.8f), u, u), brush); break;
        case UiToastKind::Status:
            target->FillEllipse(D2D1::Ellipse(pt(0, -3.5f), u, u), brush); line(0, -1, 0, 4); break;
    }
}
} // namespace fasticc
