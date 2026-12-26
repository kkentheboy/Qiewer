#include "ui/hsl_color_picker_popup.h"

#include "editor_shell_theme.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <cwctype>

namespace fasticc {

HslColor RgbToHsl(std::uint32_t rgb) noexcept {
    const double r = static_cast<double>((rgb >> 16) & 0xffu) / 255.0;
    const double g = static_cast<double>((rgb >> 8) & 0xffu) / 255.0;
    const double b = static_cast<double>(rgb & 0xffu) / 255.0;
    const double mx = std::max({r, g, b});
    const double mn = std::min({r, g, b});
    HslColor out{};
    out.l = (mx + mn) * 0.5;
    const double d = mx - mn;
    if (d > 1e-9) {
        out.s = d / (1.0 - std::fabs(2.0 * out.l - 1.0));
        if (mx == r) out.h = 60.0 * std::fmod((g - b) / d, 6.0);
        else if (mx == g) out.h = 60.0 * ((b - r) / d + 2.0);
        else out.h = 60.0 * ((r - g) / d + 4.0);
        if (out.h < 0.0) out.h += 360.0;
    }
    out.s = std::clamp(out.s, 0.0, 1.0);
    out.l = std::clamp(out.l, 0.0, 1.0);
    return out;
}

std::uint32_t HslToRgb(double h, double s, double l) noexcept {
    h = std::fmod(std::fmod(h, 360.0) + 360.0, 360.0);
    s = std::clamp(s, 0.0, 1.0);
    l = std::clamp(l, 0.0, 1.0);
    const double c = (1.0 - std::fabs(2.0 * l - 1.0)) * s;
    const double x = c * (1.0 - std::fabs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = l - c * 0.5;
    double r = 0.0, g = 0.0, b = 0.0;
    if (h < 60.0) { r = c; g = x; }
    else if (h < 120.0) { r = x; g = c; }
    else if (h < 180.0) { g = c; b = x; }
    else if (h < 240.0) { g = x; b = c; }
    else if (h < 300.0) { r = x; b = c; }
    else { r = c; b = x; }
    const auto to8 = [](double v) noexcept {
        return static_cast<std::uint32_t>(std::clamp(std::lround(v * 255.0), 0l, 255l));
    };
    return (to8(r + m) << 16u) | (to8(g + m) << 8u) | to8(b + m);
}

bool ParseHexRgb(const std::wstring& text, std::uint32_t* outRgb) noexcept {
    if (!outRgb) return false;
    std::size_t start = 0u;
    std::size_t end = text.size();
    while (start < end && std::iswspace(text[start])) ++start;
    while (end > start && std::iswspace(text[end - 1u])) --end;
    if (start < end && text[start] == L'#') ++start;
    const std::size_t len = end - start;
    if (len != 3u && len != 6u) return false;
    const auto hexDigit = [](wchar_t ch) noexcept -> int {
        if (ch >= L'0' && ch <= L'9') return ch - L'0';
        if (ch >= L'a' && ch <= L'f') return 10 + (ch - L'a');
        if (ch >= L'A' && ch <= L'F') return 10 + (ch - L'A');
        return -1;
    };
    std::uint32_t value = 0u;
    if (len == 3u) {
        const int r = hexDigit(text[start]);
        const int g = hexDigit(text[start + 1u]);
        const int b = hexDigit(text[start + 2u]);
        if (r < 0 || g < 0 || b < 0) return false;
        value = (static_cast<std::uint32_t>(r * 17) << 16u) |
                (static_cast<std::uint32_t>(g * 17) << 8u) |
                static_cast<std::uint32_t>(b * 17);
    } else {
        for (std::size_t i = 0u; i < 6u; ++i) {
            const int d = hexDigit(text[start + i]);
            if (d < 0) return false;
            value = (value << 4u) | static_cast<std::uint32_t>(d);
        }
    }
    *outRgb = value;
    return true;
}

std::wstring FormatHexRgb(std::uint32_t rgb) {
    wchar_t buf[16]{};
    swprintf_s(buf, L"#%02X%02X%02X", (rgb >> 16) & 0xffu, (rgb >> 8) & 0xffu, rgb & 0xffu);
    return buf;
}

namespace {

constexpr wchar_t kPickerClass[] = L"QiewerHslColorPickerPopup";
constexpr UINT kHexEditId = 101u;
constexpr COLORREF kSurfaceBg = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kSurfaceCard);
constexpr COLORREF kOuterBorder = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kControlBorder);
constexpr COLORREF kCardBorder = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kDivider);
constexpr COLORREF kDivider = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kDivider);
constexpr COLORREF kTitleText = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kTextPrimary);
constexpr COLORREF kMutedText = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kTextMuted);
constexpr COLORREF kAccent = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kPrimarySubmit);
constexpr COLORREF kAccentHover = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kPrimarySubmitHover);
constexpr COLORREF kAccentPressed = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kPrimarySubmitPress);
constexpr COLORREF kAccentBorder = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kBrandLightText);

constexpr std::array<std::uint32_t, 6> kPresetColors = {
    0xFFFFFFu, // 纯白
    0xF0F2F5u, // 浅灰
    0x000000u, // 纯黑
    0x438EDBu, // 证件蓝
    0xD93025u, // 证件红
    0x00B140u, // 绿幕绿
};

COLORREF ToColorRef(std::uint32_t rgb) noexcept {
    return RGB((rgb >> 16) & 0xffu, (rgb >> 8) & 0xffu, rgb & 0xffu);
}

enum class DragTarget {
    None,
    PadSL,
    SliderH,
    SliderS,
    SliderL,
};

enum class HitKind {
    None,
    Cancel,
    Apply,
    Preset0,
    Preset1,
    Preset2,
    Preset3,
    Preset4,
    Preset5,
};

int PresetIndex(HitKind kind) noexcept {
    if (kind >= HitKind::Preset0 && kind <= HitKind::Preset5) {
        return static_cast<int>(kind) - static_cast<int>(HitKind::Preset0);
    }
    return -1;
}

HitKind PresetHit(int index) noexcept {
    return static_cast<HitKind>(static_cast<int>(HitKind::Preset0) + index);
}

// Rasterizes a rounded gradient rectangle into a 32bpp top-down DIBSection
// with smooth anti-aliased corners and a 1px hairline inner border against `baseBg`.
template <class ColorAtFn>
HBITMAP CreateRoundedGradientBitmap(
    HDC dc,
    int w,
    int h,
    float radiusPx,
    COLORREF baseBg,
    COLORREF borderColor,
    ColorAtFn colorAt) {
    if (w <= 0 || h <= 0) return nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }
    auto* px = static_cast<DWORD*>(bits);
    const float halfW = std::max(0.5f, w * 0.5f - 0.5f);
    const float halfH = std::max(0.5f, h * 0.5f - 0.5f);
    const float r = std::clamp(radiusPx, 0.0f, std::min(halfW, halfH));
    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float cornerX = halfW - r;
    const float cornerY = halfH - r;
    const DWORD basePacked = qiewer::editorshell::PackBgra(baseBg);

    for (int y = 0; y < h; ++y) {
        const float py = std::fabs((static_cast<float>(y) + 0.5f) - cy);
        const float qy = py - cornerY;
        DWORD* row = px + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        for (int x = 0; x < w; ++x) {
            const float pxDist = std::fabs((static_cast<float>(x) + 0.5f) - cx);
            const float qx = pxDist - cornerX;
            float dist = 0.0f;
            if (qx <= 0.0f && qy <= 0.0f) {
                dist = std::max(qx, qy) - r;
            } else {
                const float ox = std::max(qx, 0.0f);
                const float oy = std::max(qy, 0.0f);
                dist = std::sqrt(ox * ox + oy * oy) - r;
            }
            const float outerAlpha = std::clamp(0.5f - dist, 0.0f, 1.0f);
            if (outerAlpha <= 0.0f) {
                row[x] = basePacked;
                continue;
            }
            const COLORREF interior = ToColorRef(colorAt(x, y));
            const float innerAlpha = std::clamp(0.5f - (dist + 1.0f), 0.0f, 1.0f);
            const COLORREF shape = qiewer::editorshell::BlendColorRef(borderColor, interior, innerAlpha);
            row[x] = qiewer::editorshell::PackBgra(
                qiewer::editorshell::BlendColorRef(baseBg, shape, outerAlpha));
        }
    }
    return bitmap;
}

void BlitBitmap(HDC dst, HDC screenDc, HBITMAP bmp, int x, int y, int w, int h) {
    if (!bmp) return;
    HDC src = CreateCompatibleDC(screenDc);
    if (!src) return;
    HGDIOBJ old = SelectObject(src, bmp);
    BitBlt(dst, x, y, w, h, src, 0, 0, SRCCOPY);
    SelectObject(src, old);
    DeleteDC(src);
}

struct PickerState {
    HWND hwnd = nullptr;
    HWND hexEdit = nullptr;
    WNDPROC originalHexProc = nullptr;
    UINT dpi = 96u;
    bool dwmRounded = false;
    bool hexFocused = false;
    bool syncingHex = false;
    bool done = false;
    bool applied = false;
    bool explicitCancel = false;
    bool dismissedInactive = false;
    bool dismissedByTrigger = false;

    HslColor hsl{};
    std::function<void(std::uint32_t)> onPreview;
    std::uint32_t lastPreviewRgb = 0xffffffffu;

    DragTarget drag = DragTarget::None;
    HitKind hover = HitKind::None;
    HitKind pressed = HitKind::None;

    RECT headerRect{};
    RECT padRect{};
    RECT hLabelRect{}, hBarRect{}, hValueRect{};
    RECT sLabelRect{}, sBarRect{}, sValueRect{};
    RECT lLabelRect{}, lBarRect{}, lValueRect{};
    RECT swatchRect{};
    RECT hexFrameRect{};
    RECT hexEditRect{};
    RECT rgbTextRect{};
    std::array<RECT, 6> presetRects{};
    int dividerY = 0;
    RECT cancelBtn{};
    RECT applyBtn{};
    int totalWidth = 0;
    int totalHeight = 0;

    HBITMAP padBitmap = nullptr;
    double padCachedHue = -1.0;
    HBITMAP hueBarBitmap = nullptr;
    HBITMAP satBarBitmap = nullptr;
    double satCachedH = -1.0;
    double satCachedL = -1.0;
    HBITMAP lightBarBitmap = nullptr;
    double lightCachedH = -1.0;
    double lightCachedS = -1.0;

    HFONT titleFont = nullptr;
    HFONT bodyFont = nullptr;
    HFONT smallFont = nullptr;
    HFONT monoFont = nullptr;
    HBRUSH editBgBrush = nullptr;

    int S(int dip) const noexcept { return MulDiv(dip, static_cast<int>(dpi), 96); }
    float SF(float dip) const noexcept { return dip * (static_cast<float>(dpi) / 96.0f); }

    std::uint32_t CurrentRgb() const noexcept { return HslToRgb(hsl.h, hsl.s, hsl.l); }

    void Layout() {
        const int margin = S(14);
        const int topMargin = S(12);
        const int width = S(300);
        const int innerW = width - margin * 2;
        int y = topMargin;

        headerRect = {margin, y, margin + innerW, y + S(20)};
        y = headerRect.bottom + S(8);

        padRect = {margin, y, margin + innerW, y + S(136)};
        y = padRect.bottom + S(12);

        const int labelW = S(18);
        const int valueW = S(46);
        const int sliderGap = S(8);
        const int rowH = S(22);
        const int barH = S(12);
        const int barLeft = margin + labelW + sliderGap;
        const int barRight = margin + innerW - valueW - sliderGap;

        const auto placeSliderRow = [&](RECT& labelRc, RECT& barRc, RECT& valRc) {
            labelRc = {margin, y, margin + labelW, y + rowH};
            const int barTop = y + (rowH - barH) / 2;
            barRc = {barLeft, barTop, barRight, barTop + barH};
            valRc = {barRight + sliderGap, y, margin + innerW, y + rowH};
            y += rowH + S(6);
        };
        placeSliderRow(hLabelRect, hBarRect, hValueRect);
        placeSliderRow(sLabelRect, sBarRect, sValueRect);
        placeSliderRow(lLabelRect, lBarRect, lValueRect);
        y += S(4);

        const int swatchSize = S(28);
        swatchRect = {margin, y, margin + swatchSize, y + swatchSize};
        const int hexLeft = swatchRect.right + S(8);
        const int hexW = S(102);
        hexFrameRect = {hexLeft, y, hexLeft + hexW, y + swatchSize};
        const int editH = S(20);
        hexEditRect = {
            hexFrameRect.left + S(8),
            hexFrameRect.top + (swatchSize - editH) / 2,
            hexFrameRect.right - S(8),
            hexFrameRect.top + (swatchSize + editH) / 2,
        };
        rgbTextRect = {hexFrameRect.right + S(8), y, margin + innerW, y + swatchSize};
        y = swatchRect.bottom + S(12);

        const int presetSize = S(22);
        const int presetCount = static_cast<int>(kPresetColors.size());
        const int presetSpacing = presetCount > 1
            ? (innerW - presetCount * presetSize) / (presetCount - 1)
            : 0;
        for (int i = 0; i < presetCount; ++i) {
            const int px = margin + i * (presetSize + presetSpacing);
            presetRects[static_cast<std::size_t>(i)] = {px, y, px + presetSize, y + presetSize};
        }
        y += presetSize + S(12);

        dividerY = y;
        y += S(10);

        const int btnGap = S(8);
        const int btnW = (innerW - btnGap) / 2;
        const int btnH = S(32);
        cancelBtn = {margin, y, margin + btnW, y + btnH};
        applyBtn = {margin + btnW + btnGap, y, margin + innerW, y + btnH};
        totalWidth = width;
        totalHeight = applyBtn.bottom + S(12);
    }

    void ReleaseBitmaps() {
        if (padBitmap) { DeleteObject(padBitmap); padBitmap = nullptr; }
        if (hueBarBitmap) { DeleteObject(hueBarBitmap); hueBarBitmap = nullptr; }
        if (satBarBitmap) { DeleteObject(satBarBitmap); satBarBitmap = nullptr; }
        if (lightBarBitmap) { DeleteObject(lightBarBitmap); lightBarBitmap = nullptr; }
        padCachedHue = -1.0;
        satCachedH = satCachedL = -1.0;
        lightCachedH = lightCachedS = -1.0;
    }

    void EnsureBitmaps(HDC dc) {
        const float padRadius = SF(6.0f);
        if (!padBitmap || std::fabs(padCachedHue - hsl.h) > 1e-4) {
            if (padBitmap) { DeleteObject(padBitmap); padBitmap = nullptr; }
            const int w = padRect.right - padRect.left;
            const int h = padRect.bottom - padRect.top;
            const double hue = hsl.h;
            padBitmap = CreateRoundedGradientBitmap(
                dc, w, h, padRadius, kSurfaceBg, kCardBorder,
                [hue, w, h](int x, int y) noexcept {
                    const double s = static_cast<double>(x) / std::max(1, w - 1);
                    const double l = 1.0 - static_cast<double>(y) / std::max(1, h - 1);
                    return HslToRgb(hue, s, l);
                });
            padCachedHue = hsl.h;
        }
        const float barRadius = static_cast<float>(hBarRect.bottom - hBarRect.top) * 0.5f;
        if (!hueBarBitmap) {
            const int w = hBarRect.right - hBarRect.left;
            const int h = hBarRect.bottom - hBarRect.top;
            hueBarBitmap = CreateRoundedGradientBitmap(
                dc, w, h, barRadius, kSurfaceBg, kCardBorder,
                [w](int x, int) noexcept {
                    const double hue = 360.0 * static_cast<double>(x) / std::max(1, w - 1);
                    return HslToRgb(hue, 1.0, 0.5);
                });
        }
        if (!satBarBitmap || std::fabs(satCachedH - hsl.h) > 1e-4 || std::fabs(satCachedL - hsl.l) > 1e-4) {
            if (satBarBitmap) { DeleteObject(satBarBitmap); satBarBitmap = nullptr; }
            const int w = sBarRect.right - sBarRect.left;
            const int h = sBarRect.bottom - sBarRect.top;
            const double hue = hsl.h;
            const double light = hsl.l;
            satBarBitmap = CreateRoundedGradientBitmap(
                dc, w, h, barRadius, kSurfaceBg, kCardBorder,
                [hue, light, w](int x, int) noexcept {
                    const double s = static_cast<double>(x) / std::max(1, w - 1);
                    return HslToRgb(hue, s, light);
                });
            satCachedH = hsl.h;
            satCachedL = hsl.l;
        }
        if (!lightBarBitmap || std::fabs(lightCachedH - hsl.h) > 1e-4 || std::fabs(lightCachedS - hsl.s) > 1e-4) {
            if (lightBarBitmap) { DeleteObject(lightBarBitmap); lightBarBitmap = nullptr; }
            const int w = lBarRect.right - lBarRect.left;
            const int h = lBarRect.bottom - lBarRect.top;
            const double hue = hsl.h;
            const double sat = hsl.s;
            lightBarBitmap = CreateRoundedGradientBitmap(
                dc, w, h, barRadius, kSurfaceBg, kCardBorder,
                [hue, sat, w](int x, int) noexcept {
                    const double l = static_cast<double>(x) / std::max(1, w - 1);
                    return HslToRgb(hue, sat, l);
                });
            lightCachedH = hsl.h;
            lightCachedS = hsl.s;
        }
    }

    void SyncHexText() {
        if (!hexEdit || syncingHex) return;
        syncingHex = true;
        const std::wstring formatted = FormatHexRgb(CurrentRgb());
        SetWindowTextW(hexEdit, formatted.c_str());
        syncingHex = false;
    }

    void EmitPreview() {
        if (!onPreview) return;
        const std::uint32_t rgb = CurrentRgb();
        if (rgb == lastPreviewRgb) return;
        lastPreviewRgb = rgb;
        onPreview(rgb);
    }

    void ApplyRgbKeepHueIfAchromatic(std::uint32_t rgb, bool updateHex) {
        const double previousHue = hsl.h;
        hsl = RgbToHsl(rgb);
        if (hsl.s < 1e-5) hsl.h = previousHue;
        if (updateHex) SyncHexText();
        EmitPreview();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void UpdateFromDrag(int x, int y) {
        const auto normX = [](int px, const RECT& rc) noexcept {
            return std::clamp(static_cast<double>(px - rc.left) /
                std::max(1, static_cast<int>(rc.right - rc.left - 1)), 0.0, 1.0);
        };
        const auto normY = [](int py, const RECT& rc) noexcept {
            return std::clamp(static_cast<double>(py - rc.top) /
                std::max(1, static_cast<int>(rc.bottom - rc.top - 1)), 0.0, 1.0);
        };
        switch (drag) {
            case DragTarget::PadSL:
                hsl.s = normX(x, padRect);
                hsl.l = 1.0 - normY(y, padRect);
                break;
            case DragTarget::SliderH:
                hsl.h = normX(x, hBarRect) * 359.999;
                break;
            case DragTarget::SliderS:
                hsl.s = normX(x, sBarRect);
                break;
            case DragTarget::SliderL:
                hsl.l = normX(x, lBarRect);
                break;
            case DragTarget::None:
            default:
                return;
        }
        SyncHexText();
        EmitPreview();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    HitKind HitTestButtonOrPreset(int x, int y) const noexcept {
        const POINT pt{x, y};
        if (PtInRect(&cancelBtn, pt)) return HitKind::Cancel;
        if (PtInRect(&applyBtn, pt)) return HitKind::Apply;
        for (int i = 0; i < static_cast<int>(presetRects.size()); ++i) {
            RECT hit = presetRects[static_cast<std::size_t>(i)];
            InflateRect(&hit, 2, 2);
            if (PtInRect(&hit, pt)) return PresetHit(i);
        }
        return HitKind::None;
    }

    DragTarget HitTestDrag(int x, int y) const noexcept {
        const POINT pt{x, y};
        RECT padHit = padRect;
        InflateRect(&padHit, 2, 2);
        if (PtInRect(&padHit, pt)) return DragTarget::PadSL;
        const auto barHit = [&](const RECT& rc) {
            RECT r = rc;
            InflateRect(&r, 4, 6);
            return PtInRect(&r, pt) != 0;
        };
        if (barHit(hBarRect)) return DragTarget::SliderH;
        if (barHit(sBarRect)) return DragTarget::SliderS;
        if (barHit(lBarRect)) return DragTarget::SliderL;
        return DragTarget::None;
    }
};

void DrawThumb(HDC dc, float cx, float cy, float outerRadius, COLORREF fillColor, float scale) {
    qiewer::editorshell::PaintSmoothCircle(
        dc, cx, cy, outerRadius, RGB(255, 255, 255), true, qiewer::editorshell::kNeutralIcon, std::max(1.0f, scale));
    qiewer::editorshell::PaintSmoothCircle(
        dc, cx, cy, std::max(2.0f, outerRadius - 2.4f * scale), fillColor, false, 0, 0.0f);
}

void DrawPickerButton(
    HDC dc,
    const RECT& rc,
    const wchar_t* text,
    bool accent,
    bool hovered,
    bool pressed,
    float radiusPx,
    float borderPx,
    HFONT font) {
    COLORREF fill = qiewer::editorshell::kSurfaceCard;
    COLORREF border = kCardBorder;
    COLORREF textColor = qiewer::editorshell::kTextPrimary;
    if (accent) {
        fill = pressed ? kAccentPressed : (hovered ? kAccentHover : kAccent);
        border = kAccentBorder;
        textColor = RGB(255, 255, 255);
    } else if (pressed) {
        fill = qiewer::editorshell::kBrandPressedFill;
        border = qiewer::editorshell::kToolSelectedBorder;
        textColor = qiewer::editorshell::kTextPrimary;
    } else if (hovered) {
        fill = qiewer::editorshell::kBrandHoverFill;
        border = qiewer::editorshell::kToolSelectedBorder;
        textColor = qiewer::editorshell::kTextPrimary;
    }
    qiewer::editorshell::PaintSmoothRoundRect(
        dc, rc, radiusPx, kSurfaceBg, true, fill, true, border, borderPx);
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColor);
    RECT textRect = rc;
    DrawTextW(dc, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

void PaintPicker(PickerState& st, HDC screenDc) {
    RECT client{};
    GetClientRect(st.hwnd, &client);
    const int cw = std::max<int>(1, client.right - client.left);
    const int ch = std::max<int>(1, client.bottom - client.top);

    HDC dc = CreateCompatibleDC(screenDc);
    HBITMAP buffer = CreateCompatibleBitmap(screenDc, cw, ch);
    HGDIOBJ oldBitmap = (dc && buffer) ? SelectObject(dc, buffer) : nullptr;
    HDC target = (dc && buffer) ? dc : screenDc;

    HBRUSH bgBrush = CreateSolidBrush(kSurfaceBg);
    FillRect(target, &client, bgBrush);
    DeleteObject(bgBrush);

    const float scale = static_cast<float>(st.dpi) / 96.0f;
    const float borderPx = std::max(1.0f, scale);

    // Header
    SetBkMode(target, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(target, st.titleFont);
    SetTextColor(target, kTitleText);
    RECT titleRc = st.headerRect;
    DrawTextW(target, L"背景颜色", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(target, st.smallFont);
    SetTextColor(target, kMutedText);
    RECT subtitleRc = st.headerRect;
    DrawTextW(target, L"HSL 拾色器", -1, &subtitleRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Gradient bitmaps (2D SxL pad + H/S/L bars)
    st.EnsureBitmaps(screenDc);
    BlitBitmap(target, screenDc, st.padBitmap, st.padRect.left, st.padRect.top,
               st.padRect.right - st.padRect.left, st.padRect.bottom - st.padRect.top);
    BlitBitmap(target, screenDc, st.hueBarBitmap, st.hBarRect.left, st.hBarRect.top,
               st.hBarRect.right - st.hBarRect.left, st.hBarRect.bottom - st.hBarRect.top);
    BlitBitmap(target, screenDc, st.satBarBitmap, st.sBarRect.left, st.sBarRect.top,
               st.sBarRect.right - st.sBarRect.left, st.sBarRect.bottom - st.sBarRect.top);
    BlitBitmap(target, screenDc, st.lightBarBitmap, st.lBarRect.left, st.lBarRect.top,
               st.lBarRect.right - st.lBarRect.left, st.lBarRect.bottom - st.lBarRect.top);

    const std::uint32_t currentRgb = st.CurrentRgb();
    const COLORREF currentRef = ToColorRef(currentRgb);

    // 2D pad thumb clipped to pad rect
    {
        const float px = static_cast<float>(st.padRect.left) +
            static_cast<float>(st.hsl.s) * static_cast<float>(std::max(1L, st.padRect.right - st.padRect.left - 1L));
        const float py = static_cast<float>(st.padRect.top) +
            static_cast<float>(1.0 - st.hsl.l) * static_cast<float>(std::max(1L, st.padRect.bottom - st.padRect.top - 1L));
        const int saved = SaveDC(target);
        IntersectClipRect(target, st.padRect.left, st.padRect.top, st.padRect.right, st.padRect.bottom);
        DrawThumb(target, px, py, st.SF(7.0f), currentRef, scale);
        RestoreDC(target, saved);
    }

    // Slider labels, thumbs & numeric values
    const auto drawSliderMeta = [&](const wchar_t* label, const RECT& labelRc,
                                    const RECT& barRc, const RECT& valRc,
                                    double ratio, const std::wstring& valueText,
                                    COLORREF thumbColor) {
        SelectObject(target, st.bodyFont);
        SetTextColor(target, kTitleText);
        RECT lr = labelRc;
        DrawTextW(target, label, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(target, st.bodyFont);
        SetTextColor(target, kTitleText);
        RECT vr = valRc;
        DrawTextW(target, valueText.c_str(), -1, &vr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const float tx = static_cast<float>(barRc.left) +
            static_cast<float>(std::clamp(ratio, 0.0, 1.0)) * static_cast<float>(std::max(1L, barRc.right - barRc.left - 1L));
        const float ty = static_cast<float>(barRc.top + barRc.bottom) * 0.5f;
        DrawThumb(target, tx, ty, st.SF(6.5f), thumbColor, scale);
    };
    const int hDeg = static_cast<int>(std::lround(st.hsl.h)) % 360;
    const int sPct = static_cast<int>(std::lround(st.hsl.s * 100.0));
    const int lPct = static_cast<int>(std::lround(st.hsl.l * 100.0));
    drawSliderMeta(L"H", st.hLabelRect, st.hBarRect, st.hValueRect,
                   st.hsl.h / 360.0, std::to_wstring(hDeg) + L"°",
                   ToColorRef(HslToRgb(st.hsl.h, 1.0, 0.5)));
    drawSliderMeta(L"S", st.sLabelRect, st.sBarRect, st.sValueRect,
                   st.hsl.s, std::to_wstring(sPct) + L"%", currentRef);
    drawSliderMeta(L"L", st.lLabelRect, st.lBarRect, st.lValueRect,
                   st.hsl.l, std::to_wstring(lPct) + L"%", currentRef);

    // Preview swatch + HEX input frame + RGB readout
    qiewer::editorshell::PaintSmoothRoundRect(
        target, st.swatchRect, st.SF(6.0f), kSurfaceBg, true, currentRef, true, qiewer::editorshell::kControlBorder, borderPx);
    qiewer::editorshell::PaintSmoothRoundRect(
        target, st.hexFrameRect, st.SF(5.0f), kSurfaceBg, true, kSurfaceBg, true,
        st.hexFocused ? kAccent : qiewer::editorshell::kControlBorder, borderPx);

    wchar_t rgbBuf[32]{};
    swprintf_s(rgbBuf, L"RGB %u, %u, %u",
               (currentRgb >> 16) & 0xffu, (currentRgb >> 8) & 0xffu, currentRgb & 0xffu);
    SelectObject(target, st.smallFont);
    SetTextColor(target, kMutedText);
    RECT rgbRc = st.rgbTextRect;
    DrawTextW(target, rgbBuf, -1, &rgbRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Quick preset swatches
    for (int i = 0; i < static_cast<int>(kPresetColors.size()); ++i) {
        const RECT& pr = st.presetRects[static_cast<std::size_t>(i)];
        const float cx = static_cast<float>(pr.left + pr.right) * 0.5f;
        const float cy = static_cast<float>(pr.top + pr.bottom) * 0.5f;
        const float r = static_cast<float>(pr.right - pr.left) * 0.5f;
        const bool isMatch = currentRgb == kPresetColors[static_cast<std::size_t>(i)];
        const bool isHover = PresetIndex(st.hover) == i;
        if (isMatch || isHover) {
            qiewer::editorshell::PaintSmoothCircle(
                target, cx, cy, r + st.SF(2.0f), kSurfaceBg, true,
                isMatch ? kAccent : qiewer::editorshell::kNeutralIcon, std::max(1.2f, st.SF(1.4f)));
        }
        qiewer::editorshell::PaintSmoothCircle(
            target, cx, cy, r - st.SF(1.0f), ToColorRef(kPresetColors[static_cast<std::size_t>(i)]),
            true, qiewer::editorshell::kControlBorder, borderPx);
    }

    // Divider
    HPEN divPen = CreatePen(PS_SOLID, 1, kDivider);
    HGDIOBJ oldPen = SelectObject(target, divPen);
    MoveToEx(target, st.padRect.left, st.dividerY, nullptr);
    LineTo(target, st.padRect.right, st.dividerY);
    SelectObject(target, oldPen);
    DeleteObject(divPen);

    // Cancel & Apply buttons
    const float btnRadius = st.SF(6.0f);
    DrawPickerButton(target, st.cancelBtn, L"取消", false,
                     st.hover == HitKind::Cancel, st.pressed == HitKind::Cancel,
                     btnRadius, borderPx, st.bodyFont);
    DrawPickerButton(target, st.applyBtn, L"应用", true,
                     st.hover == HitKind::Apply, st.pressed == HitKind::Apply,
                     btnRadius, borderPx, st.bodyFont);

    // Crisp outer border for non-DWM fallback
    if (!st.dwmRounded) {
        qiewer::editorshell::PaintSmoothRoundRect(
            target, client, st.SF(9.0f), kSurfaceBg, false, 0, true, kOuterBorder, borderPx);
    }

    SelectObject(target, oldFont);

    if (target != screenDc) {
        BitBlt(screenDc, 0, 0, cw, ch, target, 0, 0, SRCCOPY);
        if (oldBitmap) SelectObject(dc, oldBitmap);
    }
    if (buffer) DeleteObject(buffer);
    if (dc) DeleteDC(dc);
}

LRESULT CALLBACK HexEditSubclassProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (st) {
        if (message == WM_KEYDOWN) {
            if (wParam == VK_RETURN) {
                st->applied = true;
                st->done = true;
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                st->explicitCancel = true;
                st->done = true;
                return 0;
            }
        } else if (message == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
            return 0;
        }
    }
    return st && st->originalHexProc
        ? CallWindowProcW(st->originalHexProc, hwnd, message, wParam, lParam)
        : DefWindowProcW(hwnd, message, wParam, lParam);
}

HFONT CreateUiFont(int heightPx, int weight, const wchar_t* face);
bool RefreshPickerFonts(PickerState& st);

LRESULT CALLBACK PickerWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
        case WM_NCCREATE: {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            if (st) PaintPicker(*st, dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            if (st && reinterpret_cast<HWND>(lParam) == st->hexEdit) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, qiewer::editorshell::kTextPrimary);
                SetBkColor(hdc, kSurfaceBg);
                return reinterpret_cast<LRESULT>(st->editBgBrush);
            }
            break;
        }
        case WM_COMMAND: {
            if (st && LOWORD(wParam) == kHexEditId) {
                const UINT code = HIWORD(wParam);
                if (code == EN_SETFOCUS) {
                    st->hexFocused = true;
                    InvalidateRect(hwnd, &st->hexFrameRect, FALSE);
                } else if (code == EN_KILLFOCUS) {
                    st->hexFocused = false;
                    st->SyncHexText();
                    InvalidateRect(hwnd, &st->hexFrameRect, FALSE);
                } else if (code == EN_CHANGE && !st->syncingHex) {
                    wchar_t buf[32]{};
                    GetWindowTextW(st->hexEdit, buf, static_cast<int>(std::size(buf)));
                    std::uint32_t parsed = 0u;
                    if (ParseHexRgb(buf, &parsed)) {
                        st->ApplyRgbKeepHueIfAchromatic(parsed, false);
                    }
                }
                return 0;
            }
            break;
        }
        case WM_ACTIVATE:
            if (st && LOWORD(wParam) == WA_INACTIVE) {
                st->dismissedInactive = true;
                st->done = true;
            }
            return 0;
        case WM_LBUTTONDOWN: {
            if (!st) return 0;
            if (GetFocus() == st->hexEdit) SetFocus(hwnd);
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);
            st->drag = st->HitTestDrag(x, y);
            if (st->drag != DragTarget::None) {
                SetCapture(hwnd);
                st->UpdateFromDrag(x, y);
                return 0;
            }
            const HitKind hit = st->HitTestButtonOrPreset(x, y);
            if (hit != HitKind::None) {
                st->pressed = hit;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!st) return 0;
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);
            if (st->drag != DragTarget::None) {
                st->UpdateFromDrag(x, y);
                return 0;
            }
            const HitKind hover = st->HitTestButtonOrPreset(x, y);
            if (hover != st->hover) {
                st->hover = hover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (st && st->hover != HitKind::None) {
                st->hover = HitKind::None;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            if (!st) return 0;
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);
            const HitKind wasPressed = st->pressed;
            st->drag = DragTarget::None;
            st->pressed = HitKind::None;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (wasPressed != HitKind::None && st->HitTestButtonOrPreset(x, y) == wasPressed) {
                if (wasPressed == HitKind::Cancel) {
                    st->explicitCancel = true;
                    st->applied = false;
                    st->done = true;
                } else if (wasPressed == HitKind::Apply) {
                    st->applied = true;
                    st->done = true;
                } else {
                    const int idx = PresetIndex(wasPressed);
                    if (idx >= 0 && idx < static_cast<int>(kPresetColors.size())) {
                        st->ApplyRgbKeepHueIfAchromatic(kPresetColors[static_cast<std::size_t>(idx)], true);
                    }
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (st) {
                st->drag = DragTarget::None;
                st->pressed = HitKind::None;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_DPICHANGED: {
            if (!st) return 0;
            const UINT requestedDpi = HIWORD(wParam) ? HIWORD(wParam) : LOWORD(wParam);
            st->dpi = std::max<UINT>(96u, requestedDpi);
            st->Layout();
            (void)RefreshPickerFonts(*st); // Keep the previous font set if allocation is incomplete.

            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            RECT current{};
            GetWindowRect(hwnd, &current);
            int x = suggested ? suggested->left : current.left;
            int y = suggested ? suggested->top : current.top;
            RECT proposed{x, y, x + st->totalWidth, y + st->totalHeight};
            const HMONITOR monitor = MonitorFromRect(&proposed, MONITOR_DEFAULTTONEAREST);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info)) {
                x = std::clamp<int>(x, info.rcWork.left + st->S(6),
                    std::max<int>(info.rcWork.left + st->S(6),
                        info.rcWork.right - st->totalWidth - st->S(6)));
                y = std::clamp<int>(y, info.rcWork.top + st->S(6),
                    std::max<int>(info.rcWork.top + st->S(6),
                        info.rcWork.bottom - st->totalHeight - st->S(6)));
            }
            SetWindowPos(hwnd, nullptr, x, y, st->totalWidth, st->totalHeight,
                SWP_NOZORDER | SWP_NOACTIVATE);
            if (st->hexEdit && IsWindow(st->hexEdit)) {
                SetWindowPos(st->hexEdit, nullptr,
                    st->hexEditRect.left, st->hexEditRect.top,
                    st->hexEditRect.right - st->hexEditRect.left,
                    st->hexEditRect.bottom - st->hexEditRect.top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(st->hexEdit, nullptr, FALSE);
            }
            if (!st->dwmRounded) {
                const int radius = st->S(10);
                if (HRGN region = CreateRoundRectRgn(
                        0, 0, st->totalWidth + 1, st->totalHeight + 1, radius, radius)) {
                    if (SetWindowRgn(hwnd, region, TRUE) == 0) DeleteObject(region);
                }
            }
            st->ReleaseBitmaps();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN:
            if (st && wParam == VK_ESCAPE) { st->explicitCancel = true; st->done = true; return 0; }
            if (st && wParam == VK_RETURN) { st->applied = true; st->done = true; return 0; }
            break;
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

HFONT CreateUiFont(int heightPx, int weight, const wchar_t* face) {
    return CreateFontW(-heightPx, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

bool RefreshPickerFonts(PickerState& st) {
    HFONT nextTitle = CreateUiFont(st.S(fasticc::UiTypography::title), FW_NORMAL,
        fasticc::UiTypography::family);
    HFONT nextBody = CreateUiFont(st.S(fasticc::UiTypography::body), FW_NORMAL,
        fasticc::UiTypography::family);
    HFONT nextSmall = CreateUiFont(st.S(fasticc::UiTypography::auxiliary), FW_NORMAL,
        fasticc::UiTypography::family);
    HFONT nextMono = CreateUiFont(st.S(fasticc::UiTypography::numeric), FW_NORMAL, L"Consolas");
    if (!nextTitle || !nextBody || !nextSmall || !nextMono) {
        for (HFONT replacement : {nextTitle, nextBody, nextSmall, nextMono}) {
            if (replacement) DeleteObject(replacement);
        }
        return false;
    }

    const std::array<HFONT, 4> previous{
        st.titleFont, st.bodyFont, st.smallFont, st.monoFont};
    st.titleFont = nextTitle;
    st.bodyFont = nextBody;
    st.smallFont = nextSmall;
    st.monoFont = nextMono;
    if (st.hexEdit && IsWindow(st.hexEdit)) {
        SendMessageW(st.hexEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.monoFont), FALSE);
    }
    for (HFONT oldFont : previous) if (oldFont) DeleteObject(oldFont);
    return true;
}

} // namespace

bool ShowHslColorPicker(
    HWND owner,
    HINSTANCE instance,
    POINT anchorBelow,
    std::uint32_t initialRgb,
    std::uint32_t* outRgb,
    const std::function<void(std::uint32_t)>& onPreview,
    HWND triggerButton) {
    if (!outRgb) return false;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = &PickerWndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW (UNICODE-safe)
    wc.lpszClassName = kPickerClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    PickerState st{};
    st.hsl = RgbToHsl(initialRgb);
    if (st.hsl.s < 1e-5) st.hsl.h = 210.0; // keep 2D SxL pad vibrant on initial white/black/gray
    st.onPreview = onPreview;
    st.dpi = std::max<UINT>(96u, owner ? GetDpiForWindow(owner) : 96u);
    st.Layout();
    st.titleFont = CreateUiFont(st.S(fasticc::UiTypography::title), FW_NORMAL, fasticc::UiTypography::family);
    st.bodyFont = CreateUiFont(st.S(fasticc::UiTypography::body), FW_NORMAL, fasticc::UiTypography::family);
    st.smallFont = CreateUiFont(st.S(fasticc::UiTypography::auxiliary), FW_NORMAL, fasticc::UiTypography::family);
    st.monoFont = CreateUiFont(st.S(fasticc::UiTypography::numeric), FW_NORMAL, L"Consolas");
    st.editBgBrush = CreateSolidBrush(kSurfaceBg);

    int x = anchorBelow.x;
    int y = anchorBelow.y + st.S(6);
    const HMONITOR monitor = MonitorFromPoint(anchorBelow, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        if (y + st.totalHeight > info.rcWork.bottom) {
            y = anchorBelow.y - st.totalHeight - st.S(42);
        }
        x = std::clamp<int>(x, info.rcWork.left + st.S(6),
            std::max<int>(info.rcWork.left + st.S(6), info.rcWork.right - st.totalWidth - st.S(6)));
        y = std::clamp<int>(y, info.rcWork.top + st.S(6),
            std::max<int>(info.rcWork.top + st.S(6), info.rcWork.bottom - st.totalHeight - st.S(6)));
    }

    st.hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kPickerClass, L"", WS_POPUP | WS_CLIPCHILDREN,
        x, y, st.totalWidth, st.totalHeight,
        owner, nullptr, instance, &st);
    if (!st.hwnd) {
        DeleteObject(st.titleFont);
        DeleteObject(st.bodyFont);
        DeleteObject(st.smallFont);
        DeleteObject(st.monoFont);
        DeleteObject(st.editBgBrush);
        return false;
    }

    // Prefer native DWM rounded corners + shadow on Windows 11; fall back to region on older builds.
    constexpr DWORD kDwmwaWindowCornerPreference = 33u;
    constexpr DWORD kDwmwaBorderColor = 34u;
    constexpr DWORD kDwmwcpRound = 2u;
    const DWORD cornerPref = kDwmwcpRound;
    const COLORREF borderColor = kOuterBorder;
    if (SUCCEEDED(DwmSetWindowAttribute(st.hwnd, kDwmwaWindowCornerPreference, &cornerPref, sizeof(cornerPref)))) {
        st.dwmRounded = true;
        DwmSetWindowAttribute(st.hwnd, kDwmwaBorderColor, &borderColor, sizeof(borderColor));
    } else {
        const int radius = st.S(10);
        if (HRGN region = CreateRoundRectRgn(0, 0, st.totalWidth + 1, st.totalHeight + 1, radius, radius)) {
            if (SetWindowRgn(st.hwnd, region, TRUE) == 0) DeleteObject(region);
        }
    }

    st.hexEdit = CreateWindowExW(
        0, L"EDIT", FormatHexRgb(st.CurrentRgb()).c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_UPPERCASE,
        st.hexEditRect.left, st.hexEditRect.top,
        st.hexEditRect.right - st.hexEditRect.left,
        st.hexEditRect.bottom - st.hexEditRect.top,
        st.hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kHexEditId)), instance, nullptr);
    if (st.hexEdit) {
        SendMessageW(st.hexEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.monoFont), FALSE);
        SendMessageW(st.hexEdit, EM_SETLIMITTEXT, 7, 0);
        SetWindowLongPtrW(st.hexEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
        st.originalHexProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(st.hexEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HexEditSubclassProc)));
    }

    ShowWindow(st.hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(st.hwnd);
    SetFocus(st.hwnd);
    st.EmitPreview();

    MSG msg{};
    bool quitReceived = false;
    while (!st.done && IsWindow(st.hwnd) && (!owner || IsWindow(owner))) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got == 0) { quitReceived = true; PostQuitMessage(static_cast<int>(msg.wParam)); break; }
        if (got < 0) break;
        if (st.done) {
            // WM_ACTIVATE(WA_INACTIVE) fired synchronously inside GetMessageW
            // when the user clicked outside the picker. Swallow the dismissal
            // click on triggerButton so clicking the same button toggles closed.
            if (triggerButton && msg.hwnd == triggerButton &&
                (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONDBLCLK)) {
                st.dismissedByTrigger = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (!st.applied && !st.explicitCancel && st.dismissedInactive && !st.dismissedByTrigger &&
        !quitReceived && (!owner || IsWindow(owner)) && st.CurrentRgb() != initialRgb) {
        bool pointerOnTrigger = false;
        if (triggerButton && IsWindow(triggerButton)) {
            POINT cursor{};
            RECT triggerRect{};
            if (GetCursorPos(&cursor) && GetWindowRect(triggerButton, &triggerRect) &&
                PtInRect(&triggerRect, cursor) && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
                pointerOnTrigger = true;
            }
        }
        if (!pointerOnTrigger) st.applied = true;
    }

    if (GetCapture() == st.hwnd) ReleaseCapture();
    if (st.hexEdit && st.originalHexProc && IsWindow(st.hexEdit)) {
        SetWindowLongPtrW(st.hexEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(st.originalHexProc));
    }
    st.ReleaseBitmaps();
    if (IsWindow(st.hwnd)) DestroyWindow(st.hwnd);
    DeleteObject(st.titleFont);
    DeleteObject(st.bodyFont);
    DeleteObject(st.smallFont);
    DeleteObject(st.monoFont);
    DeleteObject(st.editBgBrush);

    if (!st.applied) return false;
    *outRgb = st.CurrentRgb();
    return true;
}

} // namespace fasticc
