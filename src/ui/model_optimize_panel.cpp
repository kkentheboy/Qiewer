#include "ui/model_optimize_panel.h"

#include "editor_shell_theme.h"
#include "ui/lucide_icons.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <tuple>
#include <vector>

namespace fasticc {

namespace {

constexpr wchar_t kPanelClassName[] = L"QiewerModelOptimizePanel";
constexpr UINT_PTR kBusyAnimTimerId = 1u;
constexpr DWORD kDwmCornerPreferenceAttr = 33u; // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmBorderColorAttr = 34u;      // DWMWA_BORDER_COLOR
constexpr DWORD kDwmCornerRound = 2u;           // DWMWCP_ROUND

// Clean Borderless Qiewer Warm-Light + Solid Amber-Bronze Palette
constexpr COLORREF kBgPanel          = RGB(241, 242, 245);
constexpr COLORREF kBgCard           = RGB(255, 255, 255);
constexpr COLORREF kBgCardDisabled   = RGB(247, 248, 250);
constexpr COLORREF kBgPill           = RGB(241, 243, 246);
constexpr COLORREF kBgPillHover      = RGB(242, 231, 219);
constexpr COLORREF kBgPillPressed    = RGB(233, 217, 199);
constexpr COLORREF kBgNeutralHover   = RGB(232, 235, 240);
constexpr COLORREF kBgNeutralPressed = RGB(221, 226, 232);
constexpr COLORREF kBgMutedPill      = RGB(224, 228, 234);
constexpr COLORREF kBgDisabledPill   = RGB(244, 245, 247);
constexpr COLORREF kSliderTrackBg    = RGB(220, 225, 232);

constexpr COLORREF kBorderOuter      = RGB(205, 210, 218);
constexpr COLORREF kBorderCard       = RGB(228, 231, 236);
constexpr COLORREF kBorderUnchecked  = RGB(196, 203, 212);
constexpr COLORREF kBorderDisabled   = RGB(220, 224, 230);
constexpr COLORREF kDivider          = RGB(241, 244, 248);
constexpr COLORREF kScrollThumb      = RGB(184, 192, 204);

constexpr COLORREF kTextTitle        = RGB(26, 32, 44);
constexpr COLORREF kTextPrimary      = RGB(34, 38, 44);
constexpr COLORREF kTextButton       = RGB(48, 56, 68);
constexpr COLORREF kTextSecondary    = RGB(72, 82, 96);
constexpr COLORREF kTextDisabled     = RGB(160, 168, 178);

constexpr COLORREF kAccent           = RGB(190, 125, 61);
constexpr COLORREF kAccentHover      = RGB(202, 139, 78);
constexpr COLORREF kAccentPressed    = RGB(164, 101, 45);
constexpr COLORREF kAccentBorder     = RGB(151, 91, 39);
constexpr COLORREF kAccentDisabled   = RGB(224, 188, 151);

constexpr COLORREF kAccentSoftBg     = RGB(249, 239, 226);
constexpr COLORREF kAccentSoftText   = RGB(136, 76, 24);

constexpr COLORREF kSuccessText      = RGB(30, 110, 72);

constexpr COLORREF kNeutralTipBg     = RGB(243, 245, 248);
constexpr COLORREF kWarnBg           = RGB(254, 240, 222);
constexpr COLORREF kWarnText         = RGB(128, 56, 10);
constexpr COLORREF kWarnTrackTint    = RGB(240, 206, 152);

constexpr COLORREF kCautionBg        = RGB(253, 246, 232);

constexpr COLORREF kDanger           = RGB(186, 56, 44);
constexpr COLORREF kDangerHover      = RGB(204, 70, 56);
constexpr COLORREF kDangerPressed    = RGB(158, 44, 34);

enum class ControlId : std::uint16_t {
    None = 0,
    CloseBtn,
    ResetBtn,

    // Section 1: Mesh Cleanup
    Sec1Toggle,
    Sec1Collapse,
    WeldVerts,
    CleanDegenerate,
    UnifyNormals,
    FillSmallHoles,
    RemoveIslands,
    TaubinSmooth,

    // Section 2: Retopology
    Sec2Toggle,
    Sec2Collapse,
    FaceTri,
    FaceQuad,
    PresetLow,
    PresetBalanced,
    PresetHigh,
    PresetRatio,
    TargetSlider,
    ApplySuggestedFaces,
    SymNone,
    SymX,
    SymY,
    SymZ,
    PreserveSharp,
    PreserveBorders,

    // Section 3: Texture Baking
    Sec3Toggle,
    Sec3Collapse,
    UvRebuildBake,
    UvPreserveOrig,
    TexAuto,
    Tex1k,
    Tex2k,
    Tex4k,
    ChanBase,
    ChanMr,
    ChanNormal,
    ChanAo,
    Pad8,
    Pad16,
    Pad32,
    AntiBleed,

    // Footer actions
    RunBtn,
    CancelBtn,
    ViewOriginalBtn,
    ViewOptimizedBtn,
    WireframeBtn,
    ExportBtn,
};

struct HitItem final {
    ControlId id = ControlId::None;
    RECT rect{};
    bool enabled = true;
    bool inScrollArea = false;
};

std::wstring FormatThousands(std::uint64_t n) {
    const std::wstring s = std::to_wstring(n);
    std::wstring out;
    out.reserve(s.size() + s.size() / 3u);
    const std::size_t len = s.size();
    for (std::size_t i = 0u; i < len; ++i) {
        if (i > 0u && ((len - i) % 3u) == 0u) out.push_back(L',');
        out.push_back(s[i]);
    }
    return out;
}

std::wstring FormatCompactFaces(std::uint32_t n) {
    if (n >= 10000u) {
        if ((n % 10000u) == 0u) {
            return std::to_wstring(n / 10000u) + L"万";
        }
        if ((n % 1000u) == 0u) {
            const std::uint32_t whole = n / 10000u;
            const std::uint32_t tenths = (n % 10000u) / 1000u;
            return std::to_wstring(whole) + L"." + std::to_wstring(tenths) + L"万";
        }
    }
    return FormatThousands(n);
}

float NormFromTargetTris(std::uint32_t target, std::uint32_t minT, std::uint32_t maxT) noexcept {
    if (maxT <= minT) return 1.0f;
    const float lin = std::clamp(
        static_cast<float>(target - minT) / static_cast<float>(maxT - minT), 0.0f, 1.0f);
    return std::sqrt(lin);
}

std::uint32_t TargetTrisFromNorm(float t, std::uint32_t minT, std::uint32_t maxT) noexcept {
    if (maxT <= minT) return maxT;
    const float clamped = std::clamp(t, 0.0f, 1.0f);
    const double raw = static_cast<double>(minT) +
                       static_cast<double>(maxT - minT) * static_cast<double>(clamped * clamped);
    const std::uint32_t rounded = qiewer::preview::optimize::RoundNiceFaceCount(raw);
    return std::clamp(rounded, minT, maxT);
}

void DrawTextBox(HDC dc, const RECT& r, const std::wstring& text, HFONT font,
                 COLORREF color, UINT flags) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    RECT copy = r;
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &copy, flags | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

void DrawHLine(HDC dc, int x0, int x1, int y, COLORREF color) noexcept {
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x0, y, nullptr);
    LineTo(dc, x1, y);
    SelectObject(dc, old);
    DeleteObject(pen);
}

} // namespace

struct ModelOptimizePanel::Impl final {
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    HWND hwnd = nullptr;
    Callbacks callbacks{};

    ipc::model3d::ModelWorkerPreviewBridge::ModelInfo modelInfo{};
    std::wstring sourcePath;
    qiewer::preview::optimize::ModelOptimizeOptions opt{};

    bool sec1Collapsed = false;
    bool sec2Collapsed = false;
    bool sec3Collapsed = false;

    bool busy = false;
    std::wstring busyText;
    std::wstring statusNotice;
    bool statusIsError = false;
    int busyTick = 0;

    int dpi = 96;
    bool dwmRounded = false;
    HFONT fontTitle = nullptr;
    HFONT fontSection = nullptr;
    HFONT fontBody = nullptr;
    HFONT fontButton = nullptr;
    HFONT fontButtonActive = nullptr;
    HFONT fontSmall = nullptr;
    HFONT fontBadge = nullptr;

    qiewer::editorshell::RoundRectSurfaceCache surfaceCache;
    qiewer::lucide::GlyphBitmapCache glyphCache;

    int scrollY = 0;
    int maxScrollY = 0;
    RECT scrollViewport{};
    RECT sliderTrackRect{};
    bool draggingSlider = false;
    ControlId hoveredId = ControlId::None;
    ControlId pressedId = ControlId::None;
    std::vector<HitItem> hits;

    int S(int dip) const noexcept {
        return MulDiv(dip, dpi, 96);
    }

    float SF(float dip) const noexcept {
        return dip * (static_cast<float>(dpi) / 96.0f);
    }

    void RecreateFonts() {
        auto del = [](HFONT& f) {
            if (f) { DeleteObject(f); f = nullptr; }
        };
        del(fontTitle);
        del(fontSection);
        del(fontBody);
        del(fontButton);
        del(fontButtonActive);
        del(fontSmall);
        del(fontBadge);
        auto makePx = [&](int logicalPx, int weight, const wchar_t* face) {
            return CreateFontW(-S(logicalPx), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
        };
        fontTitle = makePx(16, FW_SEMIBOLD, L"Microsoft YaHei UI");
        fontSection = makePx(14, FW_SEMIBOLD, L"Microsoft YaHei UI");
        fontBody = makePx(13, FW_NORMAL, L"Microsoft YaHei UI");
        fontButton = makePx(13, FW_NORMAL, L"Microsoft YaHei UI");
        fontButtonActive = makePx(13, FW_SEMIBOLD, L"Microsoft YaHei UI");
        fontSmall = makePx(12, FW_NORMAL, L"Microsoft YaHei UI");
        fontBadge = makePx(12, FW_SEMIBOLD, L"Segoe UI");
    }

    ~Impl() {
        if (fontTitle) DeleteObject(fontTitle);
        if (fontSection) DeleteObject(fontSection);
        if (fontBody) DeleteObject(fontBody);
        if (fontButton) DeleteObject(fontButton);
        if (fontButtonActive) DeleteObject(fontButtonActive);
        if (fontSmall) DeleteObject(fontSmall);
        if (fontBadge) DeleteObject(fontBadge);
        surfaceCache.Clear();
        glyphCache.Clear();
    }

    std::uint64_t OriginalTris() const noexcept {
        if (modelInfo.originalTriangleCount > 0u) return modelInfo.originalTriangleCount;
        return modelInfo.sourceFaces.triangles + modelInfo.sourceFaces.quads * 2u;
    }

    std::uint64_t CurrentTris() const noexcept {
        return modelInfo.sourceFaces.triangles + modelInfo.sourceFaces.quads * 2u;
    }

    bool HasTextures() const noexcept {
        return modelInfo.textureSummary.hasAnyTexture != 0u;
    }

    qiewer::preview::optimize::RetopoTargetPlan CurrentPlan() const noexcept {
        return qiewer::preview::optimize::BuildRetopoTargetPlan(OriginalTris(), HasTextures());
    }

    void ClampDraftTargetsToModel() noexcept {
        const auto plan = CurrentPlan();
        opt.targetTriangles = std::clamp(opt.targetTriangles, plan.minTarget, plan.maxTarget);
        opt.targetRatio = std::clamp(opt.targetRatio, 0.02f, 0.90f);
    }

    void ResetDefaultOptions() {
        opt = qiewer::preview::optimize::DefaultModelOptimizeOptions(
            OriginalTris(), modelInfo.textureSummary);
    }

    void PaintRoundBox(HDC dc, const RECT& r, float radiusDip, COLORREF baseColor,
                       bool drawFill, COLORREF fillColor,
                       bool drawBorder, COLORREF borderColor) {
        surfaceCache.Paint(
            dc, r, SF(radiusDip), baseColor,
            drawFill, fillColor, drawBorder, borderColor, std::max(1.0f, SF(1.0f)));
    }

    void DrawIcon(HDC dc, const RECT& r, qiewer::lucide::Icon icon, COLORREF color) {
        if (!glyphCache.Draw(dc, r, icon, color)) {
            qiewer::lucide::Draw(dc, r, icon, color);
        }
    }

    void UpdateSliderFromX(int mouseX) {
        const int trackW = std::max(1, static_cast<int>(sliderTrackRect.right - sliderTrackRect.left));
        const float t = std::clamp(
            static_cast<float>(mouseX - sliderTrackRect.left) / static_cast<float>(trackW), 0.0f, 1.0f);
        if (opt.useRatio) {
            const float pct = std::round((0.02f + t * 0.88f) * 100.0f) / 100.0f;
            opt.targetRatio = std::clamp(pct, 0.02f, 0.90f);
        } else {
            const auto plan = CurrentPlan();
            opt.targetTriangles = TargetTrisFromNorm(t, plan.minTarget, plan.maxTarget);
        }
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }

    void DrawCheckboxRow(HDC dc, int x, int y, int w, int h, ControlId id,
                         const std::wstring& label, bool checked, bool enabled) {
        RECT r{x, y, x + w, y + h};
        hits.push_back({id, r, enabled, true});
        const bool hov = enabled && hoveredId == id;
        const bool prs = enabled && pressedId == id;
        if (prs) {
            PaintRoundBox(dc, r, 6.0f, kBgCard, true, kBgPillPressed, false, 0);
        } else if (hov) {
            PaintRoundBox(dc, r, 6.0f, kBgCard, true, kBgPillHover, false, 0);
        }

        const int boxSz = S(16);
        const int bx = x + S(6);
        const int by = y + (h - boxSz) / 2;
        RECT box{bx, by, bx + boxSz, by + boxSz};
        const COLORREF rowBg = prs ? kBgPillPressed : (hov ? kBgPillHover : kBgCard);
        const COLORREF boxFill = !enabled ? kBgDisabledPill : (checked ? kAccent : kBgCard);
        const bool drawBoxBorder = !checked;
        const COLORREF boxBorder = !enabled ? kBorderDisabled : kBorderUnchecked;
        PaintRoundBox(dc, box, 4.0f, rowBg, true, boxFill, drawBoxBorder, boxBorder);
        if (checked) {
            HPEN checkPen = CreatePen(PS_SOLID, std::max(1, S(2)), enabled ? RGB(255, 255, 255) : kTextDisabled);
            HGDIOBJ oldP = SelectObject(dc, checkPen);
            MoveToEx(dc, bx + S(4), by + boxSz / 2, nullptr);
            LineTo(dc, bx + S(7), by + boxSz - S(4));
            LineTo(dc, bx + boxSz - S(4), by + S(4));
            SelectObject(dc, oldP);
            DeleteObject(checkPen);
        }

        RECT tr{bx + boxSz + S(10), y, x + w - S(6), y + h};
        DrawTextBox(dc, tr, label, fontBody, enabled ? kTextPrimary : kTextDisabled,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    void DrawSegmentedRow(HDC dc, int x, int y, int w, int h,
                          const std::vector<std::tuple<ControlId, std::wstring, bool, bool>>& items,
                          bool rowEnabled, COLORREF cardBg) {
        if (items.empty()) return;
        const int gap = S(6);
        const int count = static_cast<int>(items.size());
        const int segW = (w - gap * (count - 1)) / count;
        int cx = x;
        for (int i = 0; i < count; ++i) {
            const auto& [id, text, active, itemEnabled] = items[static_cast<std::size_t>(i)];
            const bool en = rowEnabled && itemEnabled;
            const int bw = (i == count - 1) ? (x + w - cx) : segW;
            RECT r{cx, y, cx + bw, y + h};
            hits.push_back({id, r, en, true});
            const bool hov = en && hoveredId == id;
            const bool prs = en && pressedId == id;
            COLORREF fill = kBgPill;
            COLORREF txt = kTextButton;
            HFONT fnt = fontButton;
            if (!en) {
                fill = kBgDisabledPill;
                txt = kTextDisabled;
            } else if (active) {
                fill = prs ? kAccentPressed : (hov ? kAccentHover : kAccent);
                txt = RGB(255, 255, 255);
                fnt = fontButtonActive;
            } else if (prs) {
                fill = kBgPillPressed;
                txt = kAccentSoftText;
            } else if (hov) {
                fill = kBgPillHover;
                txt = kAccentSoftText;
            }
            PaintRoundBox(dc, r, 7.0f, cardBg, true, fill, false, 0);
            DrawTextBox(dc, r, text, fnt, txt, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            cx += bw + gap;
        }
    }

    void DrawSectionHeader(HDC dc, int x, int y, int w, int h,
                           const wchar_t* num, const std::wstring& title,
                           ControlId toggleId, ControlId collapseId,
                           bool sectionEnabled, bool checked, bool collapsed,
                           COLORREF cardBg, const std::wstring& badgeText = {}) {
        const float cx = static_cast<float>(x + S(23));
        const float cy = static_cast<float>(y + h / 2);
        const float circleR = SF(10.5f);
        const bool badgeActive = sectionEnabled && checked;
        qiewer::editorshell::PaintSmoothCircle(
            dc, cx, cy, circleR,
            badgeActive ? kAccent : kBgMutedPill,
            false, 0, 0.0f);
        RECT br{
            static_cast<int>(std::floor(cx - circleR)),
            static_cast<int>(std::floor(cy - circleR)),
            static_cast<int>(std::ceil(cx + circleR)),
            static_cast<int>(std::ceil(cy + circleR))
        };
        DrawTextBox(dc, br, num, fontBadge, RGB(255, 255, 255),
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        const int rightReserve = badgeText.empty() ? S(62) : S(128);
        RECT titleR{br.right + S(10), y, x + w - rightReserve, y + h};
        DrawTextBox(dc, titleR, title, fontSection,
                    sectionEnabled ? kTextTitle : kTextDisabled,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        hits.push_back({collapseId, {x, y, x + w - S(46), y + h}, sectionEnabled, true});

        if (!badgeText.empty()) {
            RECT pill{x + w - S(122), y + S(7), x + w - S(12), y + h - S(7)};
            PaintRoundBox(dc, pill, 7.0f, cardBg, true, kBgPill, false, 0);
            DrawTextBox(dc, pill, badgeText, fontSmall, kTextSecondary,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            const int cbSz = S(16);
            RECT cb{x + w - S(48), y + (h - cbSz) / 2, x + w - S(48) + cbSz, y + (h + cbSz) / 2};
            hits.push_back({toggleId, {cb.left - S(4), y, cb.right + S(4), y + h}, sectionEnabled, true});
            PaintRoundBox(dc, cb, 4.0f, cardBg, true,
                          checked ? kAccent : kBgCard, !checked, kBorderUnchecked);
            if (checked) {
                HPEN p = CreatePen(PS_SOLID, std::max(1, S(2)), RGB(255, 255, 255));
                HGDIOBJ oldP = SelectObject(dc, p);
                MoveToEx(dc, cb.left + S(4), cb.top + cbSz / 2, nullptr);
                LineTo(dc, cb.left + S(7), cb.bottom - S(4));
                LineTo(dc, cb.right - S(4), cb.top + S(4));
                SelectObject(dc, oldP);
                DeleteObject(p);
            }
            const int iconSz = S(15);
            RECT chev{
                x + w - S(24),
                y + (h - iconSz) / 2,
                x + w - S(24) + iconSz,
                y + (h + iconSz) / 2
            };
            DrawIcon(dc, chev,
                     collapsed ? qiewer::lucide::Icon::ChevronRight : qiewer::lucide::Icon::ChevronDown,
                     kTextSecondary);
        }
        if (!collapsed) {
            DrawHLine(dc, x + S(12), x + w - S(12), y + h - 1, kDivider);
        }
    }

    void Paint(HDC targetDc) {
        RECT cr{};
        GetClientRect(hwnd, &cr);
        const int W = cr.right - cr.left;
        const int H = cr.bottom - cr.top;
        if (W <= 0 || H <= 0) return;

        HDC dc = CreateCompatibleDC(targetDc);
        HBITMAP bmp = CreateCompatibleBitmap(targetDc, W, H);
        HGDIOBJ oldBmp = SelectObject(dc, bmp);

        hits.clear();

        // Warm-light panel surface matching Qiewer editor shell
        HBRUSH bgBr = CreateSolidBrush(kBgPanel);
        FillRect(dc, &cr, bgBr);
        DeleteObject(bgBr);

        const int pad = S(14);
        const int headerH = S(76);
        const bool hasOpt = modelInfo.hasOptimizedVariant;
        const int footerH = hasOpt ? S(114) : (statusNotice.empty() ? S(64) : S(88));

        // =====================================================================
        // Header (clean white surface with generous vertical spacing)
        // =====================================================================
        RECT headerRect{0, 0, W, headerH};
        HBRUSH hdrBr = CreateSolidBrush(kBgCard);
        FillRect(dc, &headerRect, hdrBr);
        DeleteObject(hdrBr);

        DrawTextBox(dc, {pad, S(10), W - S(122), S(38)}, L"模型优化与重拓扑", fontTitle, kTextTitle,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Header Reset pill
        RECT resetR{W - S(112), S(11), W - S(44), S(37)};
        hits.push_back({ControlId::ResetBtn, resetR, !busy, false});
        const bool resetHov = !busy && hoveredId == ControlId::ResetBtn;
        const bool resetPrs = !busy && pressedId == ControlId::ResetBtn;
        PaintRoundBox(dc, resetR, 6.0f, kBgCard, true,
                      resetPrs ? kBgNeutralPressed : (resetHov ? kBgNeutralHover : kBgPill),
                      false, 0);
        {
            const int rIconSz = S(13);
            RECT rIconRect{resetR.left + S(9), resetR.top + (resetR.bottom - resetR.top - rIconSz) / 2,
                           resetR.left + S(9) + rIconSz, resetR.top + (resetR.bottom - resetR.top + rIconSz) / 2};
            DrawIcon(dc, rIconRect, qiewer::lucide::Icon::RotateCcw, !busy ? kTextButton : kTextDisabled);
            RECT rTxtRect{rIconRect.right + S(4), resetR.top, resetR.right - S(6), resetR.bottom};
            DrawTextBox(dc, rTxtRect, L"重置", fontSmall, !busy ? kTextButton : kTextDisabled,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        // Header Close button
        RECT closeR{W - S(38), S(11), W - S(12), S(37)};
        hits.push_back({ControlId::CloseBtn, closeR, true, false});
        if (pressedId == ControlId::CloseBtn) {
            PaintRoundBox(dc, closeR, 6.0f, kBgCard, true, kBgNeutralPressed, false, 0);
        } else if (hoveredId == ControlId::CloseBtn) {
            PaintRoundBox(dc, closeR, 6.0f, kBgCard, true, kBgNeutralHover, false, 0);
        }
        {
            const int xSz = S(15);
            RECT xr{closeR.left + (closeR.right - closeR.left - xSz) / 2,
                    closeR.top + (closeR.bottom - closeR.top - xSz) / 2,
                    closeR.left + (closeR.right - closeR.left + xSz) / 2,
                    closeR.top + (closeR.bottom - closeR.top + xSz) / 2};
            DrawIcon(dc, xr, qiewer::lucide::Icon::X, kTextButton);
        }

        // Model stats strip + texture detection pill
        std::wstring summaryStr;
        const std::uint64_t origT = OriginalTris();
        const std::uint64_t curT = CurrentTris();
        if (modelInfo.hasOptimizedVariant && modelInfo.showingOptimized && origT > 0u) {
            const double pct = (1.0 - static_cast<double>(curT) / static_cast<double>(origT)) * 100.0;
            wchar_t pctBuf[32]{};
            swprintf_s(pctBuf, L"%.1f%%", pct);
            summaryStr = FormatThousands(curT) + L" 面（原 " + FormatThousands(origT) + L"，-" + pctBuf + L"）";
        } else {
            summaryStr = L"原始：" + FormatThousands(origT) + L" 三角面";
        }
        DrawTextBox(dc, {pad, S(42), W - S(104), S(66)}, summaryStr, fontSmall,
                    (modelInfo.hasOptimizedVariant && modelInfo.showingOptimized) ? kSuccessText : kTextSecondary,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        RECT texPill{W - S(98), S(43), W - pad, S(65)};
        const bool hasTex = HasTextures();
        PaintRoundBox(dc, texPill, 8.0f, kBgCard, true,
                      hasTex ? kAccentSoftBg : kBgPill, false, 0);
        std::wstring texTag = hasTex
            ? (modelInfo.textureSummary.maxTextureEdge > 0u
                   ? (L"贴图 " + std::to_wstring(std::max(1u, modelInfo.textureSummary.maxTextureEdge / 1024u)) + L"K")
                   : L"含贴图")
            : L"无贴图";
        DrawTextBox(dc, texPill, texTag, fontSmall, hasTex ? kAccentSoftText : kTextSecondary,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        DrawHLine(dc, 0, W, headerH - 1, kBorderCard);

        // =====================================================================
        // Scrollable Middle Area: 3 Borderless White Cards on #F1F2F5 Shell
        // =====================================================================
        scrollViewport = {0, headerH, W, H - footerH};
        SaveDC(dc);
        IntersectClipRect(dc, scrollViewport.left, scrollViewport.top, scrollViewport.right, scrollViewport.bottom);

        const int contentW = W - pad * 2 - S(7);
        const int cardX = pad;
        int y = headerH + S(12) - scrollY;
        const int rowH = S(30);
        const int segH = S(30);
        const int cardHeaderH = S(40);
        const int innerPad = S(14);
        const int labelH = S(20);
        const int labelGap = S(4);
        const int groupGap = S(12);

        // ---- Card 1: 1. 优化网格 ----
        {
            const bool en = !busy;
            const bool bodyEn = en && opt.enableCleanup;
            const int bodyH = sec1Collapsed ? 0 : (S(8) + rowH * 6 + S(10));
            const int cardH = cardHeaderH + bodyH;
            PaintRoundBox(dc, {cardX, y, cardX + contentW, y + cardH}, 10.0f, kBgPanel,
                          true, kBgCard, false, 0);
            DrawSectionHeader(dc, cardX, y, contentW, cardHeaderH, L"1", L"优化网格",
                              ControlId::Sec1Toggle, ControlId::Sec1Collapse,
                              en, opt.enableCleanup, sec1Collapsed, kBgCard);
            if (!sec1Collapsed) {
                int cy = y + cardHeaderH + S(8);
                const int ix = cardX + innerPad;
                const int iw = contentW - innerPad * 2;
                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::WeldVerts, L"焊接重复顶点（缝合 UV 裂边）", opt.weldVertices, bodyEn); cy += rowH;
                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::CleanDegenerate, L"清理退化面 / 重复面 / 孤立点", opt.cleanDegenerate, bodyEn); cy += rowH;
                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::UnifyNormals, L"统一朝外法线", opt.unifyNormals, bodyEn); cy += rowH;
                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::FillSmallHoles, L"自动修补小破洞（闭合模型推荐）", opt.fillSmallHoles, bodyEn); cy += rowH;
                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::RemoveIslands, L"剔除微小浮岛噪点", opt.removeTinyIslands, bodyEn); cy += rowH;
                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::TaubinSmooth, L"轻度表面去噪平滑 (Taubin)", opt.taubinSmooth, bodyEn);
            }
            y += cardH + S(12);
        }

        // ---- Card 2: 2. 网格重拓扑 (Dynamic Presets + Bake-Risk Guidance) ----
        {
            const bool en = !busy;
            const bool bodyEn = en && opt.enableRetopo;
            const auto plan = CurrentPlan();
            const auto guidance = qiewer::preview::optimize::EvaluateRetopoGuidance(origT, opt, hasTex);
            const bool isBakeRisk = (guidance.level == qiewer::preview::optimize::RetopoGuidanceLevel::BakeRisk);
            const bool isCaution = (guidance.level == qiewer::preview::optimize::RetopoGuidanceLevel::Caution);
            const bool showSuggestPill = isBakeRisk ||
                (isCaution && hasTex && opt.enableBake &&
                 opt.uvStrategy == qiewer::preview::optimize::OptimizeUvStrategy::RebuildAndBake);

            const int guidanceH = isBakeRisk ? S(66) : (isCaution ? (showSuggestPill ? S(62) : S(42)) : S(30));
            const int bodyH = sec2Collapsed
                ? 0
                : (S(8) +
                   labelH + labelGap + segH + groupGap +   // Face type
                   labelH + labelGap + segH + S(10) +      // Dynamic presets
                   S(46) + S(8) +                          // Non-linear slider
                   guidanceH + groupGap +                  // Bake / geometry guidance box
                   labelH + labelGap + segH + groupGap +   // Symmetry axis
                   rowH * 2 + S(10));                      // Sharp + border checkboxes
            const int cardH = cardHeaderH + bodyH;
            PaintRoundBox(dc, {cardX, y, cardX + contentW, y + cardH}, 10.0f, kBgPanel,
                          true, kBgCard, false, 0);
            DrawSectionHeader(dc, cardX, y, contentW, cardHeaderH, L"2", L"网格重拓扑",
                              ControlId::Sec2Toggle, ControlId::Sec2Collapse,
                              en, opt.enableRetopo, sec2Collapsed, kBgCard);
            if (!sec2Collapsed) {
                int cy = y + cardHeaderH + S(8);
                const int ix = cardX + innerPad;
                const int iw = contentW - innerPad * 2;

                // Face type
                DrawTextBox(dc, {ix, cy, ix + iw, cy + labelH}, L"拓扑面类型", fontSmall,
                            bodyEn ? kTextSecondary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += labelH + labelGap;
                DrawSegmentedRow(dc, ix, cy, iw, segH, {
                    {ControlId::FaceTri, L"三角形（通用）", opt.faceType == qiewer::preview::optimize::OptimizeFaceType::Triangles, true},
                    {ControlId::FaceQuad, L"四边形优先", opt.faceType == qiewer::preview::optimize::OptimizeFaceType::QuadDominant, true},
                }, bodyEn, kBgCard);
                cy += segH + groupGap;

                // Dynamic presets scaled to current model
                DrawTextBox(dc, {ix, cy, ix + iw, cy + labelH}, L"目标面数预设", fontSmall,
                            bodyEn ? kTextSecondary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += labelH + labelGap;
                DrawSegmentedRow(dc, ix, cy, iw, segH, {
                    {ControlId::PresetLow, FormatCompactFaces(plan.presetLow),
                     !opt.useRatio && opt.targetTriangles == plan.presetLow, true},
                    {ControlId::PresetBalanced, FormatCompactFaces(plan.presetBalanced),
                     !opt.useRatio && opt.targetTriangles == plan.presetBalanced, true},
                    {ControlId::PresetHigh, FormatCompactFaces(plan.presetHigh),
                     !opt.useRatio && opt.targetTriangles == plan.presetHigh, true},
                    {ControlId::PresetRatio, L"按比例", opt.useRatio, true},
                }, bodyEn, kBgCard);
                cy += segH + S(10);

                // Slider header row (primary count + right-aligned percentage / approximate tris)
                std::wstring leftVal;
                std::wstring rightVal;
                float normT = 0.0f;
                if (opt.useRatio) {
                    const int pct = static_cast<int>(std::lround(opt.targetRatio * 100.0f));
                    leftVal = L"保留比例：" + std::to_wstring(pct) + L"%";
                    rightVal = L"约 " + FormatThousands(guidance.effectiveTargetTris) + L" 面";
                    normT = std::clamp((opt.targetRatio - 0.02f) / 0.88f, 0.0f, 1.0f);
                } else {
                    const std::uint32_t clamped = std::clamp(opt.targetTriangles, plan.minTarget, plan.maxTarget);
                    normT = NormFromTargetTris(clamped, plan.minTarget, plan.maxTarget);
                    leftVal = L"目标三角面：" + FormatThousands(clamped);
                    const int pct = static_cast<int>(std::lround(guidance.retainedRatio * 100.0f));
                    rightVal = L"约 " + std::to_wstring(std::max(1, pct)) + L"%";
                }
                DrawTextBox(dc, {ix, cy, ix + iw - S(104), cy + S(20)}, leftVal, fontBody,
                            bodyEn ? kTextPrimary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                DrawTextBox(dc, {ix + iw - S(104), cy, ix + iw, cy + S(20)}, rightVal, fontSmall,
                            bodyEn ? kTextSecondary : kTextDisabled, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                // Interactive track + low-face bake-risk zone tint + safe floor tick + smooth thumb
                const int trackY = cy + S(33);
                sliderTrackRect = {ix + S(7), trackY - S(3), ix + iw - S(7), trackY + S(4)};
                hits.push_back({ControlId::TargetSlider, {ix, cy + S(20), ix + iw, cy + S(46)}, bodyEn, true});
                PaintRoundBox(dc, sliderTrackRect, 3.5f, kBgCard, true, kSliderTrackBg, false, 0);

                const int trackW = std::max(1, static_cast<int>(sliderTrackRect.right - sliderTrackRect.left));
                const bool showSafeMarker = bodyEn && hasTex && opt.enableBake &&
                    opt.uvStrategy == qiewer::preview::optimize::OptimizeUvStrategy::RebuildAndBake &&
                    plan.safeBakeMin > plan.minTarget && origT > plan.safeBakeMin;
                int safeX = sliderTrackRect.left;
                if (showSafeMarker) {
                    float safeNorm = 0.0f;
                    if (opt.useRatio) {
                        const float safeRatio = static_cast<float>(plan.safeBakeMin) /
                            static_cast<float>(std::max<std::uint64_t>(1u, origT));
                        safeNorm = std::clamp((safeRatio - 0.02f) / 0.88f, 0.0f, 1.0f);
                    } else {
                        safeNorm = NormFromTargetTris(plan.safeBakeMin, plan.minTarget, plan.maxTarget);
                    }
                    safeX = sliderTrackRect.left + static_cast<int>(std::lround(safeNorm * trackW));
                    if (safeX > sliderTrackRect.left + S(2)) {
                        PaintRoundBox(dc,
                                      {sliderTrackRect.left, sliderTrackRect.top, safeX, sliderTrackRect.bottom},
                                      3.5f, kBgCard, true, kWarnTrackTint, false, 0);
                    }
                }

                const int thumbX = sliderTrackRect.left + static_cast<int>(std::lround(normT * trackW));
                const COLORREF activeFill = !bodyEn ? kBorderDisabled : (isBakeRisk ? kDanger : kAccent);
                const COLORREF activeBorder = !bodyEn ? kBorderDisabled : (isBakeRisk ? kDangerPressed : kAccentBorder);
                if (thumbX > sliderTrackRect.left) {
                    PaintRoundBox(dc, {sliderTrackRect.left, sliderTrackRect.top, thumbX, sliderTrackRect.bottom},
                                  3.5f, kBgCard, true, activeFill, false, 0);
                }

                if (showSafeMarker && safeX > sliderTrackRect.left + S(2)) {
                    HPEN tickPen = CreatePen(PS_SOLID, 1, kAccentSoftText);
                    HGDIOBJ oldTp = SelectObject(dc, tickPen);
                    MoveToEx(dc, safeX, sliderTrackRect.top - S(4), nullptr);
                    LineTo(dc, safeX, sliderTrackRect.bottom + S(4));
                    SelectObject(dc, oldTp);
                    DeleteObject(tickPen);
                }

                const float thumbR = SF(7.5f);
                qiewer::editorshell::PaintSmoothCircle(
                    dc, static_cast<float>(thumbX), static_cast<float>(trackY),
                    thumbR, RGB(255, 255, 255), true,
                    bodyEn ? kTextTitle : kTextDisabled, std::max(1.0f, SF(1.3f)));
                qiewer::editorshell::PaintSmoothCircle(
                    dc, static_cast<float>(thumbX), static_cast<float>(trackY),
                    std::max(2.0f, thumbR - SF(3.0f)),
                    activeBorder, false, 0, 0.0f);
                cy += S(46) + S(8);

                // Contextual Texture-Baking & Geometry Guidance Card (borderless soft tint)
                RECT gBox{ix, cy, ix + iw, cy + guidanceH};
                if (isBakeRisk) {
                    PaintRoundBox(dc, gBox, 7.0f, kBgCard, true, kWarnBg, false, 0);
                    const std::wstring msg = L"面数低于 " + FormatCompactFaces(plan.safeBakeMin) +
                        L" 易致轮廓偏差、贴图拉伸或薄壁穿帮";
                    DrawTextBox(dc, {gBox.left + S(10), gBox.top + S(6), gBox.right - S(10), gBox.top + S(38)},
                                msg, fontSmall, kWarnText, DT_LEFT | DT_WORDBREAK);
                    RECT fixBtn{gBox.right - S(116), gBox.bottom - S(26), gBox.right - S(8), gBox.bottom - S(5)};
                    hits.push_back({ControlId::ApplySuggestedFaces, fixBtn, bodyEn, true});
                    const bool fixHov = bodyEn && hoveredId == ControlId::ApplySuggestedFaces;
                    PaintRoundBox(dc, fixBtn, 5.0f, kWarnBg, true,
                                  fixHov ? kAccentHover : kAccent, false, 0);
                    DrawTextBox(dc, fixBtn, L"建议 ≥ " + FormatCompactFaces(guidance.suggestedMinTris),
                                fontSmall, RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                } else if (isCaution) {
                    PaintRoundBox(dc, gBox, 7.0f, kBgCard, true, kCautionBg, false, 0);
                    if (showSuggestPill) {
                        DrawTextBox(dc, {gBox.left + S(10), gBox.top + S(6), gBox.right - S(10), gBox.top + S(34)},
                                    L"面数偏低，细小结构烘焙法线/贴图时可能轻微走样",
                                    fontSmall, kAccentSoftText, DT_LEFT | DT_WORDBREAK);
                        RECT fixBtn{gBox.right - S(116), gBox.bottom - S(25), gBox.right - S(8), gBox.bottom - S(5)};
                        hits.push_back({ControlId::ApplySuggestedFaces, fixBtn, bodyEn, true});
                        const bool fixHov = bodyEn && hoveredId == ControlId::ApplySuggestedFaces;
                        PaintRoundBox(dc, fixBtn, 5.0f, kCautionBg, true,
                                      fixHov ? kAccentHover : kAccent, false, 0);
                        DrawTextBox(dc, fixBtn, L"恢复 ≥ " + FormatCompactFaces(guidance.suggestedMinTris),
                                    fontSmall, RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    } else {
                        DrawTextBox(dc, {gBox.left + S(10), gBox.top + S(4), gBox.right - S(10), gBox.bottom - S(4)},
                                    L"面数极低，尖锐棱角与细小轮廓将明显简化",
                                    fontSmall, kAccentSoftText, DT_LEFT | DT_VCENTER | DT_WORDBREAK);
                    }
                } else {
                    const wchar_t* tip =
                        (guidance.level == qiewer::preview::optimize::RetopoGuidanceLevel::HighDetail)
                        ? L"轻度减面：轮廓几乎无损，贴图精度高，体积缩减有限"
                        : (hasTex
                               ? L"均衡推荐：兼顾轻量化与 UV 贴图/法线贴合精度"
                               : L"均衡推荐：兼顾模型轻量化与几何轮廓保真");
                    PaintRoundBox(dc, gBox, 6.0f, kBgCard, true, kNeutralTipBg, false, 0);
                    DrawTextBox(dc, {gBox.left + S(10), gBox.top, gBox.right - S(10), gBox.bottom},
                                tip, fontSmall, bodyEn ? kTextSecondary : kTextDisabled,
                                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
                cy += guidanceH + groupGap;

                // Symmetry axis
                DrawTextBox(dc, {ix, cy, ix + iw, cy + labelH}, L"对称轴镜像优化", fontSmall,
                            bodyEn ? kTextSecondary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += labelH + labelGap;
                DrawSegmentedRow(dc, ix, cy, iw, segH, {
                    {ControlId::SymNone, L"关", opt.symmetryAxis == qiewer::preview::optimize::OptimizeSymmetryAxis::None, true},
                    {ControlId::SymX, L"X 轴", opt.symmetryAxis == qiewer::preview::optimize::OptimizeSymmetryAxis::X, true},
                    {ControlId::SymY, L"Y 轴", opt.symmetryAxis == qiewer::preview::optimize::OptimizeSymmetryAxis::Y, true},
                    {ControlId::SymZ, L"Z 轴", opt.symmetryAxis == qiewer::preview::optimize::OptimizeSymmetryAxis::Z, true},
                }, bodyEn, kBgCard);
                cy += segH + groupGap;

                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::PreserveSharp, L"保护硬边 / 锐利轮廓 (45°)", opt.preserveSharpEdges, bodyEn); cy += rowH;
                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::PreserveBorders, L"保护开放边界（防布片收缩）", opt.preserveBorders, bodyEn);
            }
            y += cardH + S(12);
        }

        // ---- Card 3: 3. 烘焙纹理 (AUTO GRAYED OUT WHEN !hasAnyTexture!) ----
        {
            const bool hasTex3 = HasTextures();
            const COLORREF cardFill = hasTex3 ? kBgCard : kBgCardDisabled;
            const bool cardEn = !busy && hasTex3;
            const bool bodyEn = cardEn && opt.enableBake;
            const bool bakeMapsEn = bodyEn && (opt.uvStrategy == qiewer::preview::optimize::OptimizeUvStrategy::RebuildAndBake);
            const bool showBody = !sec3Collapsed;
            const int bodyH = showBody
                ? (S(8) +
                   labelH + labelGap + segH + groupGap +
                   labelH + labelGap + segH + groupGap +
                   labelH + labelGap + segH + groupGap +
                   labelH + labelGap + segH + S(10) +
                   rowH + S(10))
                : 0;
            const int cardH = cardHeaderH + bodyH;
            PaintRoundBox(dc, {cardX, y, cardX + contentW, y + cardH}, 10.0f, kBgPanel,
                          true, cardFill, false, 0);
            DrawSectionHeader(dc, cardX, y, contentW, cardHeaderH, L"3", L"烘焙纹理",
                              ControlId::Sec3Toggle, ControlId::Sec3Collapse,
                              cardEn, hasTex3 && opt.enableBake, sec3Collapsed, cardFill,
                              hasTex3 ? std::wstring{} : L"无贴图 · 已跳过");
            if (showBody) {
                int cy = y + cardHeaderH + S(8);
                const int ix = cardX + innerPad;
                const int iw = contentW - innerPad * 2;

                DrawTextBox(dc, {ix, cy, ix + iw, cy + labelH}, L"UV 与烘焙策略（无光影）", fontSmall,
                            bodyEn ? kTextSecondary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += labelH + labelGap;
                DrawSegmentedRow(dc, ix, cy, iw, segH, {
                    {ControlId::UvRebuildBake, L"重展 UV + 无光影烘焙", opt.uvStrategy == qiewer::preview::optimize::OptimizeUvStrategy::RebuildAndBake, true},
                    {ControlId::UvPreserveOrig, L"保留原 UV", opt.uvStrategy == qiewer::preview::optimize::OptimizeUvStrategy::PreserveOriginalUv, true},
                }, bodyEn, cardFill);
                cy += segH + groupGap;

                DrawTextBox(dc, {ix, cy, ix + iw, cy + labelH}, L"输出贴图分辨率", fontSmall,
                            bakeMapsEn ? kTextSecondary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += labelH + labelGap;
                DrawSegmentedRow(dc, ix, cy, iw, segH, {
                    {ControlId::TexAuto, L"跟随原图", opt.targetTextureSize == 0u, true},
                    {ControlId::Tex1k, L"1K", opt.targetTextureSize == 1024u, true},
                    {ControlId::Tex2k, L"2K", opt.targetTextureSize == 2048u, true},
                    {ControlId::Tex4k, L"4K", opt.targetTextureSize == 4096u, true},
                }, bakeMapsEn, cardFill);
                cy += segH + groupGap;

                DrawTextBox(dc, {ix, cy, ix + iw, cy + labelH}, L"迁移贴图通道", fontSmall,
                            bakeMapsEn ? kTextSecondary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += labelH + labelGap;
                const auto& ts = modelInfo.textureSummary;
                const bool hasBase = ts.HasChannel(qiewer::preview::optimize::kTexChannelBaseColor);
                const bool hasMr = ts.HasChannel(qiewer::preview::optimize::kTexChannelRoughness) ||
                                   ts.HasChannel(qiewer::preview::optimize::kTexChannelMetallic);
                const bool hasAo = ts.HasChannel(qiewer::preview::optimize::kTexChannelAo);
                DrawSegmentedRow(dc, ix, cy, iw, segH, {
                    {ControlId::ChanBase, L"颜色", opt.bakeBaseColor && hasBase, hasBase},
                    {ControlId::ChanMr, L"粗糙/金属", opt.bakeMetallicRoughness && hasMr, hasMr},
                    {ControlId::ChanNormal, L"法线", opt.bakeNormal, true},
                    {ControlId::ChanAo, L"AO", opt.bakeAo && hasAo, hasAo},
                }, bakeMapsEn, cardFill);
                cy += segH + groupGap;

                DrawTextBox(dc, {ix, cy, ix + iw, cy + labelH}, L"接缝边缘外扩", fontSmall,
                            bakeMapsEn ? kTextSecondary : kTextDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += labelH + labelGap;
                DrawSegmentedRow(dc, ix, cy, iw, segH, {
                    {ControlId::Pad8, L"8 px", opt.edgePaddingPx == 8u, true},
                    {ControlId::Pad16, L"16 px · 推荐", opt.edgePaddingPx == 16u, true},
                    {ControlId::Pad32, L"32 px", opt.edgePaddingPx == 32u, true},
                }, bakeMapsEn, cardFill);
                cy += segH + S(10);

                DrawCheckboxRow(dc, ix, cy, iw, rowH, ControlId::AntiBleed, L"薄片防穿射过滤（法线同向）", opt.antiBleedNormalFilter, bakeMapsEn);
            }
            y += cardH + S(12);
        }

        const int totalContentH = (y + scrollY) - (headerH + S(12));
        const int viewH = std::max(1, static_cast<int>(scrollViewport.bottom - scrollViewport.top));
        maxScrollY = std::max(0, totalContentH - viewH + S(8));
        if (scrollY > maxScrollY) scrollY = maxScrollY;

        // Clear scrollbar thumb
        if (maxScrollY > 0) {
            const int barX = W - S(7);
            const int barTop = scrollViewport.top + S(6);
            const int barH = std::max(S(24), viewH - S(12));
            const int thumbH = std::max(S(28), static_cast<int>(barH * (static_cast<float>(viewH) / static_cast<float>(totalContentH))));
            const int thumbY = barTop + static_cast<int>((barH - thumbH) * (static_cast<float>(scrollY) / static_cast<float>(maxScrollY)));
            PaintRoundBox(dc, {barX, thumbY, barX + S(5), thumbY + thumbH}, 2.5f, kBgPanel, true, kScrollThumb, false, 0);
        }

        RestoreDC(dc, -1);

        // =====================================================================
        // Fixed Bottom Footer
        // =====================================================================
        const int footY = H - footerH;
        RECT footRect{0, footY, W, H};
        HBRUSH footBr = CreateSolidBrush(kBgCard);
        FillRect(dc, &footRect, footBr);
        DeleteObject(footBr);
        DrawHLine(dc, 0, W, footY, kBorderCard);

        int fy = footY + S(12);
        if (busy) {
            const int cancelW = S(76);
            RECT progBg{pad, fy + S(22), W - pad - cancelW - S(10), fy + S(30)};
            PaintRoundBox(dc, progBg, 4.0f, kBgCard, true, kSliderTrackBg, false, 0);
            const int pw = progBg.right - progBg.left;
            const int segW = std::max(S(40), pw / 3);
            const int phase = (busyTick * S(8)) % std::max(1, pw + segW);
            const int sx0 = std::clamp(progBg.left + phase - segW, progBg.left, progBg.right);
            const int sx1 = std::clamp(progBg.left + phase, progBg.left, progBg.right);
            if (sx1 > sx0) {
                PaintRoundBox(dc, {sx0, progBg.top, sx1, progBg.bottom}, 4.0f, kBgCard, true, kAccent, false, 0);
            }

            DrawTextBox(dc, {pad, fy, W - pad - cancelW - S(10), fy + S(18)},
                        busyText.empty() ? L"正在优化模型并迁移贴图…" : busyText,
                        fontSmall, kTextPrimary, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            RECT cancelR{W - pad - cancelW, fy + S(2), W - pad, fy + S(38)};
            hits.push_back({ControlId::CancelBtn, cancelR, true, false});
            const bool cHov = hoveredId == ControlId::CancelBtn;
            const bool cPrs = pressedId == ControlId::CancelBtn;
            PaintRoundBox(dc, cancelR, 8.0f, kBgCard, true,
                          cPrs ? kDangerPressed : (cHov ? kDangerHover : kDanger), false, 0);
            DrawTextBox(dc, cancelR, L"取消", fontSection, RGB(255, 255, 255),
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (hasOpt) {
            // Row 1: Secondary comparison & re-run tools [原模型 | 优化后] [线框] [重新优化]
            const int rowW = W - pad * 2;
            const int gap = S(6);
            const int rowBtnH = S(32);
            const int origW = S(74);
            const int optW = S(74);
            const int wireW = S(74);
            const int rerunW = std::max(S(74), rowW - origW - optW - wireW - gap * 3);
            int bx = pad;

            auto drawSecBtn = [&](ControlId id, int bw, const wchar_t* text, bool active,
                                  const qiewer::lucide::Icon* iconOpt) {
                RECT r{bx, fy, bx + bw, fy + rowBtnH};
                hits.push_back({id, r, true, false});
                const bool hov = hoveredId == id;
                const bool prs = pressedId == id;
                COLORREF fill = kBgPill;
                COLORREF tc = kTextButton;
                HFONT fnt = fontButton;
                if (active) {
                    fill = prs ? kAccentPressed : (hov ? kAccentHover : kAccent);
                    tc = RGB(255, 255, 255);
                    fnt = fontButtonActive;
                } else if (prs) {
                    fill = kBgPillPressed;
                    tc = kAccentSoftText;
                } else if (hov) {
                    fill = kBgPillHover;
                    tc = kAccentSoftText;
                }
                PaintRoundBox(dc, r, 7.0f, kBgCard, true, fill, false, 0);
                if (iconOpt) {
                    const int iSz = S(14);
                    const int ix0 = r.left + S(11);
                    const int iy0 = r.top + (rowBtnH - iSz) / 2;
                    DrawIcon(dc, {ix0, iy0, ix0 + iSz, iy0 + iSz}, *iconOpt, tc);
                    DrawTextBox(dc, {ix0 + iSz + S(5), r.top, r.right - S(6), r.bottom}, text,
                                fnt, tc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                } else {
                    DrawTextBox(dc, r, text, fnt, tc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
                bx += bw + gap;
            };

            const auto wireIcon = qiewer::lucide::Icon::Grid3x3;
            drawSecBtn(ControlId::ViewOriginalBtn, origW, L"原模型", !modelInfo.showingOptimized, nullptr);
            drawSecBtn(ControlId::ViewOptimizedBtn, optW, L"优化后", modelInfo.showingOptimized, nullptr);
            drawSecBtn(ControlId::WireframeBtn, wireW, L"线框", false, &wireIcon);
            drawSecBtn(ControlId::RunBtn, rerunW, L"重新优化", false, nullptr);
            fy += rowBtnH + S(10);

            // Row 2: Full-width primary solid bronze Export CTA
            RECT expR{pad, fy, W - pad, fy + S(40)};
            hits.push_back({ControlId::ExportBtn, expR, true, false});
            const bool expHov = hoveredId == ControlId::ExportBtn;
            const bool expPrs = pressedId == ControlId::ExportBtn;
            PaintRoundBox(dc, expR, 8.0f, kBgCard, true,
                          expPrs ? kAccentPressed : (expHov ? kAccentHover : kAccent),
                          false, 0);
            {
                const int iSz = S(16);
                const int txtCenterBias = expR.left + (expR.right - expR.left) / 2 - S(46);
                const int iy0 = expR.top + (S(40) - iSz) / 2;
                DrawIcon(dc, {txtCenterBias, iy0, txtCenterBias + iSz, iy0 + iSz},
                         qiewer::lucide::Icon::Download, RGB(255, 255, 255));
                DrawTextBox(dc, {txtCenterBias + iSz + S(6), expR.top, expR.right - S(8), expR.bottom},
                            L"导出模型…", fontSection, RGB(255, 255, 255),
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }
        } else {
            // Primary CTA button
            const bool canRun = opt.enableCleanup || opt.enableRetopo || (HasTextures() && opt.enableBake);
            RECT runR{pad, fy, W - pad, fy + S(40)};
            hits.push_back({ControlId::RunBtn, runR, canRun, false});
            const bool runHov = canRun && hoveredId == ControlId::RunBtn;
            const bool runPrs = canRun && pressedId == ControlId::RunBtn;
            PaintRoundBox(dc, runR, 8.0f, kBgCard, true,
                          !canRun ? kAccentDisabled : (runPrs ? kAccentPressed : (runHov ? kAccentHover : kAccent)),
                          false, 0);
            DrawTextBox(dc, runR, L"开始优化预览", fontSection,
                        RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (!statusNotice.empty()) {
                DrawTextBox(dc, {pad, fy + S(46), W - pad, H - S(6)}, statusNotice, fontSmall,
                            statusIsError ? kDanger : kTextSecondary,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }

        // Manual hairline border fallback when Windows 11 DWM rounded border is unavailable
        if (!dwmRounded) {
            HPEN borderPen = CreatePen(PS_SOLID, 1, kBorderOuter);
            HGDIOBJ oldBp = SelectObject(dc, borderPen);
            HGDIOBJ oldNb = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, 0, 0, W, H);
            SelectObject(dc, oldNb);
            SelectObject(dc, oldBp);
            DeleteObject(borderPen);
        }

        BitBlt(targetDc, 0, 0, W, H, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
    }

    ControlId HitTest(int x, int y, bool* outEnabled = nullptr) const noexcept {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            if (it->inScrollArea && (y < scrollViewport.top || y >= scrollViewport.bottom)) continue;
            if (x >= it->rect.left && x < it->rect.right && y >= it->rect.top && y < it->rect.bottom) {
                if (outEnabled) *outEnabled = it->enabled;
                return it->id;
            }
        }
        if (outEnabled) *outEnabled = false;
        return ControlId::None;
    }

    void HandleClick(ControlId id, int x) {
        using namespace qiewer::preview::optimize;
        const auto plan = CurrentPlan();
        switch (id) {
        case ControlId::CloseBtn:
            ShowWindow(hwnd, SW_HIDE);
            if (callbacks.onVisibilityChanged) callbacks.onVisibilityChanged(false);
            return;
        case ControlId::ResetBtn:
            ResetDefaultOptions();
            statusNotice.clear();
            break;
        case ControlId::Sec1Toggle: opt.enableCleanup = !opt.enableCleanup; break;
        case ControlId::Sec1Collapse: sec1Collapsed = !sec1Collapsed; break;
        case ControlId::WeldVerts: opt.weldVertices = !opt.weldVertices; break;
        case ControlId::CleanDegenerate: opt.cleanDegenerate = !opt.cleanDegenerate; break;
        case ControlId::UnifyNormals: opt.unifyNormals = !opt.unifyNormals; break;
        case ControlId::FillSmallHoles: opt.fillSmallHoles = !opt.fillSmallHoles; break;
        case ControlId::RemoveIslands: opt.removeTinyIslands = !opt.removeTinyIslands; break;
        case ControlId::TaubinSmooth: opt.taubinSmooth = !opt.taubinSmooth; break;

        case ControlId::Sec2Toggle: opt.enableRetopo = !opt.enableRetopo; break;
        case ControlId::Sec2Collapse: sec2Collapsed = !sec2Collapsed; break;
        case ControlId::FaceTri: opt.faceType = OptimizeFaceType::Triangles; break;
        case ControlId::FaceQuad: opt.faceType = OptimizeFaceType::QuadDominant; break;
        case ControlId::PresetLow: opt.useRatio = false; opt.targetTriangles = plan.presetLow; break;
        case ControlId::PresetBalanced: opt.useRatio = false; opt.targetTriangles = plan.presetBalanced; break;
        case ControlId::PresetHigh: opt.useRatio = false; opt.targetTriangles = plan.presetHigh; break;
        case ControlId::PresetRatio: opt.useRatio = true; break;
        case ControlId::TargetSlider:
            draggingSlider = true;
            SetCapture(hwnd);
            UpdateSliderFromX(x);
            return;
        case ControlId::ApplySuggestedFaces: {
            const auto g = EvaluateRetopoGuidance(OriginalTris(), opt, HasTextures());
            if (opt.useRatio) {
                const std::uint64_t denom = std::max<std::uint64_t>(1u, OriginalTris());
                opt.targetRatio = std::clamp(
                    static_cast<float>(g.suggestedMinTris) / static_cast<float>(denom), 0.02f, 0.90f);
            } else {
                opt.targetTriangles = std::clamp(g.suggestedMinTris, plan.minTarget, plan.maxTarget);
            }
            break;
        }
        case ControlId::SymNone: opt.symmetryAxis = OptimizeSymmetryAxis::None; break;
        case ControlId::SymX: opt.symmetryAxis = OptimizeSymmetryAxis::X; break;
        case ControlId::SymY: opt.symmetryAxis = OptimizeSymmetryAxis::Y; break;
        case ControlId::SymZ: opt.symmetryAxis = OptimizeSymmetryAxis::Z; break;
        case ControlId::PreserveSharp: opt.preserveSharpEdges = !opt.preserveSharpEdges; break;
        case ControlId::PreserveBorders: opt.preserveBorders = !opt.preserveBorders; break;

        case ControlId::Sec3Toggle: opt.enableBake = !opt.enableBake; break;
        case ControlId::Sec3Collapse: sec3Collapsed = !sec3Collapsed; break;
        case ControlId::UvRebuildBake: opt.uvStrategy = OptimizeUvStrategy::RebuildAndBake; break;
        case ControlId::UvPreserveOrig: opt.uvStrategy = OptimizeUvStrategy::PreserveOriginalUv; break;
        case ControlId::TexAuto: opt.targetTextureSize = 0u; break;
        case ControlId::Tex1k: opt.targetTextureSize = 1024u; break;
        case ControlId::Tex2k: opt.targetTextureSize = 2048u; break;
        case ControlId::Tex4k: opt.targetTextureSize = 4096u; break;
        case ControlId::ChanBase: opt.bakeBaseColor = !opt.bakeBaseColor; break;
        case ControlId::ChanMr: opt.bakeMetallicRoughness = !opt.bakeMetallicRoughness; break;
        case ControlId::ChanNormal: opt.bakeNormal = !opt.bakeNormal; break;
        case ControlId::ChanAo: opt.bakeAo = !opt.bakeAo; break;
        case ControlId::Pad8: opt.edgePaddingPx = 8u; break;
        case ControlId::Pad16: opt.edgePaddingPx = 16u; break;
        case ControlId::Pad32: opt.edgePaddingPx = 32u; break;
        case ControlId::AntiBleed: opt.antiBleedNormalFilter = !opt.antiBleedNormalFilter; break;

        case ControlId::RunBtn:
            statusNotice.clear();
            if (callbacks.onRunOptimize) callbacks.onRunOptimize(opt);
            return;
        case ControlId::CancelBtn:
            if (callbacks.onCancelOptimize) callbacks.onCancelOptimize();
            return;
        case ControlId::ViewOriginalBtn:
            if (modelInfo.showingOptimized && callbacks.onSwitchVariant) callbacks.onSwitchVariant(false);
            return;
        case ControlId::ViewOptimizedBtn:
            if (!modelInfo.showingOptimized && callbacks.onSwitchVariant) callbacks.onSwitchVariant(true);
            return;
        case ControlId::WireframeBtn:
            if (callbacks.onToggleWireframe) callbacks.onToggleWireframe();
            return;
        case ControlId::ExportBtn:
            if (callbacks.onExportModel) callbacks.onExportModel();
            return;
        default:
            return;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<Impl*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            if (self) self->hwnd = hwnd;
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            const int mx = GET_X_LPARAM(lp);
            const int my = GET_Y_LPARAM(lp);
            if (self->draggingSlider) {
                self->UpdateSliderFromX(mx);
                return 0;
            }
            bool enabled = false;
            const ControlId hid = self->HitTest(mx, my, &enabled);
            const ControlId nextHover = enabled ? hid : ControlId::None;
            if (nextHover != self->hoveredId) {
                self->hoveredId = nextHover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->hoveredId != ControlId::None || self->pressedId != ControlId::None) {
                self->hoveredId = ControlId::None;
                self->pressedId = ControlId::None;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const int mx = GET_X_LPARAM(lp);
            const int my = GET_Y_LPARAM(lp);
            bool enabled = false;
            const ControlId id = self->HitTest(mx, my, &enabled);
            if (enabled && id != ControlId::None) {
                self->pressedId = id;
                if (id == ControlId::TargetSlider) {
                    self->HandleClick(id, mx);
                } else {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const int mx = GET_X_LPARAM(lp);
            const int my = GET_Y_LPARAM(lp);
            if (self->draggingSlider) {
                self->draggingSlider = false;
                self->pressedId = ControlId::None;
                ReleaseCapture();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            const ControlId wasPressed = self->pressedId;
            self->pressedId = ControlId::None;
            if (wasPressed != ControlId::None) {
                bool enabled = false;
                const ControlId upId = self->HitTest(mx, my, &enabled);
                if (enabled && upId == wasPressed) {
                    self->HandleClick(upId, mx);
                } else {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            self->draggingSlider = false;
            self->pressedId = ControlId::None;
            return 0;
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            const int step = self->S(42);
            self->scrollY = std::clamp(self->scrollY - (delta > 0 ? step : -step), 0, self->maxScrollY);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                ShowWindow(hwnd, SW_HIDE);
                if (self->callbacks.onVisibilityChanged) self->callbacks.onVisibilityChanged(false);
                return 0;
            }
            break;
        case WM_TIMER:
            if (wp == kBusyAnimTimerId && self->busy) {
                ++self->busyTick;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_DPICHANGED:
            self->dpi = HIWORD(wp);
            self->surfaceCache.Clear();
            self->glyphCache.Clear();
            self->RecreateFonts();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

ModelOptimizePanel::~ModelOptimizePanel() {
    Destroy();
}

void ModelOptimizePanel::Initialize(HWND owner, HINSTANCE instance, Callbacks callbacks) {
    Destroy();
    impl_ = new Impl();
    impl_->owner = owner;
    impl_->instance = instance;
    impl_->callbacks = std::move(callbacks);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Impl::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPanelClassName;
    if (!GetClassInfoExW(instance, kPanelClassName, &wc)) {
        RegisterClassExW(&wc);
    }

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kPanelClassName,
        L"模型优化与重拓扑",
        WS_POPUP | WS_CLIPCHILDREN,
        0, 0, 388, 1040,
        owner,
        nullptr,
        instance,
        impl_);

    if (hwnd_) {
        impl_->dpi = static_cast<int>(GetDpiForWindow(hwnd_));
        if (impl_->dpi <= 0) impl_->dpi = 96;
        impl_->RecreateFonts();
        const DWORD pref = kDwmCornerRound;
        impl_->dwmRounded = SUCCEEDED(DwmSetWindowAttribute(
            hwnd_, kDwmCornerPreferenceAttr, &pref, sizeof(pref)));
        const COLORREF borderCol = kBorderOuter;
        (void)DwmSetWindowAttribute(hwnd_, kDwmBorderColorAttr, &borderCol, sizeof(borderCol));
    }
}

void ModelOptimizePanel::Destroy() noexcept {
    if (hwnd_) {
        KillTimer(hwnd_, kBusyAnimTimerId);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    delete impl_;
    impl_ = nullptr;
}

void ModelOptimizePanel::Show() {
    if (!hwnd_ || !impl_) return;
    UpdatePosition();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(hwnd_, nullptr, FALSE);
    if (impl_->callbacks.onVisibilityChanged) impl_->callbacks.onVisibilityChanged(true);
}

void ModelOptimizePanel::Hide() {
    if (!hwnd_ || !impl_) return;
    if (IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_HIDE);
        if (impl_->callbacks.onVisibilityChanged) impl_->callbacks.onVisibilityChanged(false);
    }
}

void ModelOptimizePanel::Toggle() {
    if (IsVisible()) Hide();
    else Show();
}

bool ModelOptimizePanel::IsVisible() const noexcept {
    return hwnd_ && IsWindowVisible(hwnd_) != FALSE;
}

void ModelOptimizePanel::UpdatePosition() noexcept {
    if (!hwnd_ || !impl_ || !impl_->owner || !IsWindow(impl_->owner)) return;
    if (IsIconic(impl_->owner)) {
        ShowWindow(hwnd_, SW_HIDE);
        return;
    }
    const int newDpi = static_cast<int>(GetDpiForWindow(impl_->owner));
    if (newDpi > 0 && newDpi != impl_->dpi) {
        impl_->dpi = newDpi;
        impl_->surfaceCache.Clear();
        impl_->glyphCache.Clear();
        impl_->RecreateFonts();
    }

    RECT client{};
    GetClientRect(impl_->owner, &client);
    POINT tl{client.left, client.top};
    POINT br{client.right, client.bottom};
    ClientToScreen(impl_->owner, &tl);
    ClientToScreen(impl_->owner, &br);

    const int clientW = std::max(1, static_cast<int>(br.x - tl.x));
    const int clientH = std::max(1, static_cast<int>(br.y - tl.y));
    const int panelW = std::min(impl_->S(388),
                                std::max(impl_->S(328), clientW - impl_->S(32)));
    const int idealH = impl_->S(1140);
    const int maxH = std::max(impl_->S(400), clientH - impl_->S(72));
    int panelH = std::min(idealH, maxH);

    int x = br.x - panelW - impl_->S(16);
    int y = tl.y + (clientH - panelH) / 2;

    HMONITOR mon = MonitorFromWindow(impl_->owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        const int workW = std::max(1, static_cast<int>(mi.rcWork.right - mi.rcWork.left - impl_->S(16)));
        const int workH = std::max(1, static_cast<int>(mi.rcWork.bottom - mi.rcWork.top - impl_->S(16)));
        panelH = std::min(panelH, workH);
        const int clampedW = std::min(panelW, workW);
        x = std::clamp<int>(static_cast<int>(br.x) - clampedW - impl_->S(16),
                            static_cast<int>(mi.rcWork.left) + impl_->S(8),
                            std::max<int>(static_cast<int>(mi.rcWork.left) + impl_->S(8),
                                          static_cast<int>(mi.rcWork.right) - clampedW - impl_->S(8)));
        y = std::clamp<int>(static_cast<int>(tl.y) + (clientH - panelH) / 2,
                            static_cast<int>(mi.rcWork.top) + impl_->S(8),
                            std::max<int>(static_cast<int>(mi.rcWork.top) + impl_->S(8),
                                          static_cast<int>(mi.rcWork.bottom) - panelH - impl_->S(8)));
        SetWindowPos(hwnd_, HWND_TOP, x, y, clampedW, panelH, SWP_NOACTIVATE);
        return;
    }

    SetWindowPos(hwnd_, HWND_TOP, x, y, panelW, panelH, SWP_NOACTIVATE);
}

void ModelOptimizePanel::SyncModelState(
    const ipc::model3d::ModelWorkerPreviewBridge::ModelInfo& info,
    const std::wstring& sourcePath,
    bool resetDraft) {
    if (!impl_) return;
    impl_->modelInfo = info;
    impl_->sourcePath = sourcePath;
    if (resetDraft) {
        impl_->ResetDefaultOptions();
        impl_->scrollY = 0;
        impl_->statusNotice.clear();
        impl_->statusIsError = false;
    } else {
        impl_->ClampDraftTargetsToModel();
    }
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void ModelOptimizePanel::SetBusy(bool busy, const std::wstring& statusText) {
    if (!impl_) return;
    impl_->busy = busy;
    impl_->busyText = statusText;
    if (hwnd_) {
        if (busy) {
            impl_->busyTick = 0;
            SetTimer(hwnd_, kBusyAnimTimerId, 60u, nullptr);
        } else {
            KillTimer(hwnd_, kBusyAnimTimerId);
        }
        if (IsWindowVisible(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void ModelOptimizePanel::SetStatusNotice(const std::wstring& notice, bool isError) {
    if (!impl_) return;
    impl_->statusNotice = notice;
    impl_->statusIsError = isError;
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

} // namespace fasticc
