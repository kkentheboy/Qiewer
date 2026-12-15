#pragma once

// Shared, logical-pixel visual grammar for embedded professional editors. This
// deliberately owns only shell chrome and common action placement; each editor
// keeps its own document controls and HWND lifetime.
#include <windows.h>
#include <initializer_list>
#include <algorithm>
#include <cmath>
#include <vector>
#include "ui/lucide_icons.h"
#include "ui_theme.h"

namespace qiewer::editorshell {

inline constexpr COLORREF ToColorRef(const fasticc::UiRgb& rgb) noexcept {
    return RGB(rgb.r, rgb.g, rgb.b);
}

inline constexpr COLORREF kBrandAccent = ToColorRef(fasticc::UiPalette::kBrandAccent);
inline constexpr COLORREF kPrimarySubmit = ToColorRef(fasticc::UiPalette::kPrimarySubmit);
inline constexpr COLORREF kPrimarySubmitHover = ToColorRef(fasticc::UiPalette::kPrimarySubmitHover);
inline constexpr COLORREF kPrimarySubmitPress = ToColorRef(fasticc::UiPalette::kPrimarySubmitPress);
inline constexpr COLORREF kToolAccent = ToColorRef(fasticc::UiPalette::kToolAccent);
inline constexpr COLORREF kToolSelectedFill = ToColorRef(fasticc::UiPalette::kToolSelectedFill);
inline constexpr COLORREF kToolSelectedHover = ToColorRef(fasticc::UiPalette::kToolSelectedHover);
inline constexpr COLORREF kToolSelectedPress = ToColorRef(fasticc::UiPalette::kToolSelectedPress);
inline constexpr COLORREF kToolSelectedBorder = ToColorRef(fasticc::UiPalette::kToolSelectedBorder);
inline constexpr COLORREF kToolSelectedText = ToColorRef(fasticc::UiPalette::kToolSelectedText);
inline constexpr COLORREF kBrandLightFill = ToColorRef(fasticc::UiPalette::kBrandLightFill);
inline constexpr COLORREF kBrandLightBorder = ToColorRef(fasticc::UiPalette::kBrandLightBorder);
inline constexpr COLORREF kBrandLightText = ToColorRef(fasticc::UiPalette::kBrandLightText);
inline constexpr COLORREF kSurfaceCard = ToColorRef(fasticc::UiPalette::kSurfaceCard);
inline constexpr COLORREF kTextPrimary = ToColorRef(fasticc::UiPalette::kTextPrimary);
inline constexpr COLORREF kTextSecondary = ToColorRef(fasticc::UiPalette::kTextSecondary);
inline constexpr COLORREF kTextMuted = ToColorRef(fasticc::UiPalette::kTextMuted);
inline constexpr COLORREF kTextDisabled = ToColorRef(fasticc::UiPalette::kTextDisabled);
inline constexpr COLORREF kControlBorder = ToColorRef(fasticc::UiPalette::kControlBorder);
inline constexpr COLORREF kGroupBg = ToColorRef(fasticc::UiPalette::kGroupBg);
inline constexpr COLORREF kDividerColor = ToColorRef(fasticc::UiPalette::kDivider);
inline constexpr COLORREF kFeedbackSuccess = ToColorRef(fasticc::UiPalette::kFeedbackSuccess);
inline constexpr COLORREF kFeedbackError = ToColorRef(fasticc::UiPalette::kFeedbackError);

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
inline constexpr COLORREF kPanelColor = ToColorRef(fasticc::UiPalette::kSurfacePanel);
inline constexpr COLORREF kPanelBorderColor = ToColorRef(fasticc::UiPalette::kShellBorder);
inline constexpr COLORREF kTextColor = ToColorRef(fasticc::UiPalette::kTextPrimary);
inline constexpr COLORREF kSelectedColor = ToColorRef(fasticc::UiPalette::kBrandLightFill);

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
inline constexpr int kHistoryHeaderHeight = 38;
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
inline ULONGLONG MonotonicMillisecondsNow() noexcept {
    static const ULONGLONG frequency = []() noexcept -> ULONGLONG {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) && value.QuadPart > 0
            ? static_cast<ULONGLONG>(value.QuadPart)
            : 0u;
    }();
    if (frequency != 0u) {
        LARGE_INTEGER counter{};
        if (QueryPerformanceCounter(&counter) && counter.QuadPart > 0) {
            const ULONGLONG ticks = static_cast<ULONGLONG>(counter.QuadPart);
            const ULONGLONG seconds = ticks / frequency;
            const ULONGLONG remainder = ticks % frequency;
            const ULONGLONG ms = seconds * 1000ull + (remainder * 1000ull) / frequency;
            return ms == 0u ? 1u : ms;
        }
    }
    const ULONGLONG fallback = GetTickCount64();
    return fallback == 0u ? 1u : fallback;
}
inline RECT EntryAnimatedRect(const RECT& target, const RECT& source, ULONGLONG startedAt) noexcept {
    if (!startedAt || source.right <= source.left || source.bottom <= source.top) return target;
    const ULONGLONG now = MonotonicMillisecondsNow();
    const ULONGLONG elapsed = now >= startedAt ? now - startedAt : 0u;
    const double t = std::clamp(static_cast<double>(elapsed) / kEntryAnimationDurationMs, 0.0, 1.0);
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
        case ToolGlyph::Mask: icon = Icon::Scissors; break;
        case ToolGlyph::Annotation: icon = Icon::Pencil; break;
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
        case ToolGlyph::Fit: icon = Icon::Scan; break;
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
// the equivalent drawing in main.cpp. Keep the dual-accent state palette
// aligned: normal actions merge into the panel, selected tools use low-saturation
// blue (#EDF3FA / #CADBEC / #365D86), and primary submit uses deep amber (#965B28).
constexpr ButtonVisual ResolveButtonVisual(
    bool enabled,
    bool pressed,
    bool selected,
    bool hovered,
    bool exitAction = false) noexcept {
    ButtonVisual visual{};
    if (!enabled) {
        visual.text = kTextDisabled;
    } else if (selected) {
        visual.background = pressed ? kToolSelectedPress :
            (hovered ? kToolSelectedHover : kToolSelectedFill);
        visual.text = kToolSelectedText;
        visual.border = kToolSelectedBorder;
        visual.drawSurface = true;
        visual.drawBorder = true;
    } else if (pressed) {
        visual.background = exitAction ? RGB(212, 216, 220) : kBrandLightBorder;
        visual.text = exitAction ? kTextPrimary : kBrandLightText;
        visual.drawSurface = true;
    } else if (hovered) {
        visual.background = exitAction ? RGB(224, 227, 230) : kBrandLightFill;
        visual.text = exitAction ? kTextPrimary : kBrandLightText;
        visual.drawSurface = true;
    }
    return visual;
}

inline COLORREF BlendColorRef(COLORREF back, COLORREF front, float alpha) noexcept {
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    const auto lerpChannel = [a](int b, int f) -> BYTE {
        return static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(b + (f - b) * a)), 0, 255));
    };
    return RGB(
        lerpChannel(GetRValue(back), GetRValue(front)),
        lerpChannel(GetGValue(back), GetGValue(front)),
        lerpChannel(GetBValue(back), GetBValue(front)));
}

inline DWORD PackBgra(COLORREF c) noexcept {
    return (static_cast<DWORD>(GetRValue(c)) << 16) |
           (static_cast<DWORD>(GetGValue(c)) << 8) |
           static_cast<DWORD>(GetBValue(c));
}

inline void RasterizeSmoothRoundRectPixels(
    DWORD* pixels,
    int w,
    int h,
    float radiusPx,
    COLORREF baseColor,
    bool drawFill,
    COLORREF fillColor,
    bool drawBorder,
    COLORREF borderColor,
    float borderWidthPx = 1.0f) noexcept {
    const float halfW = std::max(0.5f, w * 0.5f - (drawBorder ? 0.5f : 0.0f));
    const float halfH = std::max(0.5f, h * 0.5f - (drawBorder ? 0.5f : 0.0f));
    const float r = std::clamp(radiusPx, 0.0f, std::min(halfW, halfH));
    const float bw = drawBorder ? std::max(1.0f, borderWidthPx) : 0.0f;
    const COLORREF interiorColor = drawFill ? fillColor : baseColor;
    const DWORD basePacked = PackBgra(baseColor);
    const DWORD interiorPacked = PackBgra(interiorColor);

    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float cornerStartX = halfW - r;
    const float cornerStartY = halfH - r;
    // Fast interior span along X when well inside the top/bottom corners.
    const float innerSpanLimitX = std::max(0.0f, halfW - bw - 0.5f);
    const float innerSpanLimitY = std::max(0.0f, cornerStartY - bw - 0.5f);
    const int fastLeftX = std::clamp(static_cast<int>(std::ceil(cx - innerSpanLimitX)), 0, w);
    const int fastRightX = std::clamp(static_cast<int>(std::floor(cx + innerSpanLimitX)), 0, w);

    const auto shadePixel = [&](float dist) noexcept -> DWORD {
        const float outerAlpha = std::clamp(0.5f - dist, 0.0f, 1.0f);
        if (outerAlpha <= 0.0f) return basePacked;
        COLORREF shapeColor = interiorColor;
        if (drawBorder) {
            const float innerAlpha = std::clamp(0.5f - (dist + bw), 0.0f, 1.0f);
            shapeColor = BlendColorRef(borderColor, interiorColor, innerAlpha);
        }
        return PackBgra(BlendColorRef(baseColor, shapeColor, outerAlpha));
    };

    for (int y = 0; y < h; ++y) {
        const float py = std::fabs((static_cast<float>(y) + 0.5f) - cy);
        const float qy = py - cornerStartY;
        DWORD* row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        if (py <= innerSpanLimitY && fastLeftX < fastRightX) {
            for (int x = 0; x < fastLeftX; ++x) {
                const float px = std::fabs((static_cast<float>(x) + 0.5f) - cx);
                row[x] = shadePixel(px - halfW);
            }
            std::fill(row + fastLeftX, row + fastRightX, interiorPacked);
            for (int x = fastRightX; x < w; ++x) {
                const float px = std::fabs((static_cast<float>(x) + 0.5f) - cx);
                row[x] = shadePixel(px - halfW);
            }
            continue;
        }
        for (int x = 0; x < w; ++x) {
            const float px = std::fabs((static_cast<float>(x) + 0.5f) - cx);
            const float qx = px - cornerStartX;
            float dist = 0.0f;
            if (qx <= 0.0f && qy <= 0.0f) {
                dist = std::max(qx, qy) - r;
                if (dist <= -bw - 0.5f) {
                    row[x] = interiorPacked;
                    continue;
                }
            } else if (qx > 0.0f && qy > 0.0f) {
                dist = std::sqrt(qx * qx + qy * qy) - r;
            } else {
                dist = std::max(qx, qy) - r;
            }
            row[x] = shadePixel(dist);
        }
    }
}

// Bounded UI-thread presentation cache for frequently repainted rounded button
// surfaces, eliminating per-WM_DRAWITEM heap allocations and SDF recomputation.
class RoundRectSurfaceCache {
public:
    static constexpr std::size_t kMaxEntries = 64u;
    static constexpr int kMaxCachedWidth = 512;
    static constexpr int kMaxCachedHeight = 160;

    RoundRectSurfaceCache() = default;
    ~RoundRectSurfaceCache() noexcept { Clear(); }
    RoundRectSurfaceCache(const RoundRectSurfaceCache&) = delete;
    RoundRectSurfaceCache& operator=(const RoundRectSurfaceCache&) = delete;

    void Clear() noexcept {
        for (auto& entry : entries_) {
            if (entry.bitmap) {
                DeleteObject(entry.bitmap);
                entry.bitmap = nullptr;
            }
        }
        entries_.clear();
        scratchPixels_.clear();
        scratchPixels_.shrink_to_fit();
        if (memDc_) {
            DeleteDC(memDc_);
            memDc_ = nullptr;
        }
        clock_ = 0u;
    }

    void Paint(
        HDC dc,
        const RECT& rect,
        float radiusPx,
        COLORREF baseColor,
        bool drawFill,
        COLORREF fillColor,
        bool drawBorder,
        COLORREF borderColor,
        float borderWidthPx = 1.0f) noexcept {
        const int w = rect.right - rect.left;
        const int h = rect.bottom - rect.top;
        if (!dc || w <= 0 || h <= 0) return;
        if (!drawFill && !drawBorder) return;

        if (w <= kMaxCachedWidth && h <= kMaxCachedHeight) {
            const Key key{
                w,
                h,
                static_cast<int>(std::lround(radiusPx * 10.0f)),
                baseColor & 0x00FFFFFFu,
                drawFill ? (fillColor & 0x00FFFFFFu) : 0u,
                drawBorder ? (borderColor & 0x00FFFFFFu) : 0u,
                drawBorder ? static_cast<int>(std::lround(std::max(1.0f, borderWidthPx) * 10.0f)) : 0,
                drawFill,
                drawBorder
            };
            if (EnsureDc(dc)) {
                HBITMAP bmp = FindOrCreate(dc, key, radiusPx, borderWidthPx);
                if (bmp) {
                    const HGDIOBJ oldBmp = SelectObject(memDc_, bmp);
                    if (oldBmp && oldBmp != HGDI_ERROR) {
                        BitBlt(dc, rect.left, rect.top, w, h, memDc_, 0, 0, SRCCOPY);
                        SelectObject(memDc_, oldBmp);
                        return;
                    }
                }
            }
        }

        const std::size_t pixelCount = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        if (scratchPixels_.size() < pixelCount) {
            scratchPixels_.resize(pixelCount);
        }
        RasterizeSmoothRoundRectPixels(
            scratchPixels_.data(), w, h, radiusPx, baseColor,
            drawFill, fillColor, drawBorder, borderColor, borderWidthPx);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(dc, rect.left, rect.top, w, h, 0, 0, w, h,
            scratchPixels_.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    }

    std::size_t Size() const noexcept { return entries_.size(); }

private:
    struct Key {
        int w = 0;
        int h = 0;
        int radiusTenths = 0;
        COLORREF baseColor = 0;
        COLORREF fillColor = 0;
        COLORREF borderColor = 0;
        int borderTenths = 0;
        bool drawFill = false;
        bool drawBorder = false;

        bool operator==(const Key& o) const noexcept {
            return w == o.w && h == o.h && radiusTenths == o.radiusTenths &&
                baseColor == o.baseColor && fillColor == o.fillColor &&
                borderColor == o.borderColor && borderTenths == o.borderTenths &&
                drawFill == o.drawFill && drawBorder == o.drawBorder;
        }
    };

    struct Entry {
        Key key{};
        HBITMAP bitmap = nullptr;
        std::uint64_t lastUsed = 0u;
    };

    bool EnsureDc(HDC dc) noexcept {
        if (memDc_) return true;
        memDc_ = CreateCompatibleDC(dc);
        return memDc_ != nullptr;
    }

    HBITMAP FindOrCreate(HDC dc, const Key& key, float radiusPx, float borderWidthPx) noexcept {
        for (auto& entry : entries_) {
            if (entry.key == key && entry.bitmap) {
                entry.lastUsed = ++clock_;
                return entry.bitmap;
            }
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = key.w;
        bmi.bmiHeader.biHeight = -key.h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) {
            if (dib) DeleteObject(dib);
            return nullptr;
        }
        RasterizeSmoothRoundRectPixels(
            static_cast<DWORD*>(bits), key.w, key.h, radiusPx,
            key.baseColor, key.drawFill, key.fillColor,
            key.drawBorder, key.borderColor, borderWidthPx);
        GdiFlush();
        if (entries_.size() >= kMaxEntries) {
            auto victim = std::min_element(entries_.begin(), entries_.end(),
                [](const Entry& a, const Entry& b) { return a.lastUsed < b.lastUsed; });
            if (victim != entries_.end()) {
                if (victim->bitmap) DeleteObject(victim->bitmap);
                victim->key = key;
                victim->bitmap = dib;
                victim->lastUsed = ++clock_;
                return dib;
            }
        }
        entries_.push_back(Entry{key, dib, ++clock_});
        return dib;
    }

    HDC memDc_ = nullptr;
    std::uint64_t clock_ = 0u;
    std::vector<Entry> entries_;
    std::vector<DWORD> scratchPixels_;
};

inline void PaintSmoothRoundRect(
    HDC dc,
    const RECT& rect,
    float radiusPx,
    COLORREF baseColor,
    bool drawFill,
    COLORREF fillColor,
    bool drawBorder,
    COLORREF borderColor,
    float borderWidthPx = 1.0f) noexcept {
    const int w = rect.right - rect.left;
    const int h = rect.bottom - rect.top;
    if (!dc || w <= 0 || h <= 0) return;
    if (!drawFill && !drawBorder) return;

    std::vector<DWORD> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    RasterizeSmoothRoundRectPixels(
        pixels.data(), w, h, radiusPx, baseColor,
        drawFill, fillColor, drawBorder, borderColor, borderWidthPx);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(dc, rect.left, rect.top, w, h, 0, 0, w, h,
        pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
}

inline void PaintSmoothCircle(
    HDC dc,
    float cx,
    float cy,
    float radiusPx,
    COLORREF fillColor,
    bool drawBorder = false,
    COLORREF borderColor = 0,
    float borderWidthPx = 1.0f) noexcept {
    if (!dc || radiusPx <= 0.0f) return;
    const int left = static_cast<int>(std::floor(cx - radiusPx - 2.0f));
    const int top = static_cast<int>(std::floor(cy - radiusPx - 2.0f));
    const int right = static_cast<int>(std::ceil(cx + radiusPx + 2.0f));
    const int bottom = static_cast<int>(std::ceil(cy + radiusPx + 2.0f));
    const int w = right - left;
    const int h = bottom - top;
    if (w <= 0 || h <= 0 || w > 512 || h > 512) return;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC memDc = CreateCompatibleDC(dc);
    HBITMAP dib = memDc ? CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    HGDIOBJ oldBmp = (memDc && dib) ? SelectObject(memDc, dib) : nullptr;
    if (oldBmp && oldBmp != HGDI_ERROR && bits &&
        BitBlt(memDc, 0, 0, w, h, dc, left, top, SRCCOPY)) {
        auto* pixels = static_cast<DWORD*>(bits);
        const float bw = drawBorder ? std::max(1.0f, borderWidthPx) : 0.0f;
        for (int y = 0; y < h; ++y) {
            const float dy = (static_cast<float>(top + y) + 0.5f) - cy;
            DWORD* row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
            for (int x = 0; x < w; ++x) {
                const float dx = (static_cast<float>(left + x) + 0.5f) - cx;
                const float dist = std::sqrt(dx * dx + dy * dy) - radiusPx;
                const float outerAlpha = std::clamp(0.5f - dist, 0.0f, 1.0f);
                if (outerAlpha <= 0.0f) continue;
                const DWORD bgPacked = row[x];
                const COLORREF bgColor = RGB(
                    (bgPacked >> 16) & 0xFF,
                    (bgPacked >> 8) & 0xFF,
                    bgPacked & 0xFF);
                COLORREF shapeColor = fillColor;
                if (drawBorder) {
                    const float innerAlpha = std::clamp(0.5f - (dist + bw), 0.0f, 1.0f);
                    shapeColor = BlendColorRef(borderColor, fillColor, innerAlpha);
                }
                row[x] = PackBgra(BlendColorRef(bgColor, shapeColor, outerAlpha));
            }
        }
        BitBlt(dc, left, top, w, h, memDc, 0, 0, SRCCOPY);
    }
    if (oldBmp && oldBmp != HGDI_ERROR) SelectObject(memDc, oldBmp);
    if (dib) DeleteObject(dib);
    if (memDc) DeleteDC(memDc);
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
    if (visual.drawSurface || visual.drawBorder) {
        PaintSmoothRoundRect(
            dc,
            rect,
            std::max(2.0f, static_cast<float>(radiusPx) * 0.5f),
            kPanelColor,
            visual.drawSurface,
            visual.background,
            visual.drawBorder,
            visual.border,
            1.0f);
    }
}

} // namespace qiewer::editorshell
