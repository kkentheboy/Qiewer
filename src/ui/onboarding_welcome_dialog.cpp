#include "onboarding_welcome_dialog.h"
#include "onboarding_tips.h"
#include "onboarding_welcome_layout.h"
#include "../ui_theme.h"

#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <windowsx.h>
#include <webp/decode.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")

namespace fasticc {
namespace {

constexpr wchar_t kOnboardingClassName[] = L"QiewerOnboardingWelcomeDialog";
constexpr wchar_t kOnboardingDimClassName[] = L"QiewerOnboardingDimBackdrop";
constexpr int kDialogWidthDip = 848;
constexpr int kDialogHeightDip = 520;
constexpr int kSlideCount = static_cast<int>(kOnboardingWelcomeSlides.size());

constexpr COLORREF ToColorRef(UiRgb c) noexcept {
    return RGB(c.r, c.g, c.b);
}

inline Gdiplus::Color ToGpColor(UiRgb c, BYTE a = 255u) noexcept {
    return Gdiplus::Color(a, c.r, c.g, c.b);
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) {
    path.Reset();
    const float maxR = std::min(r.Width, r.Height) * 0.5f;
    const float rad = std::clamp(radius, 0.0f, maxR);
    if (rad <= 0.1f) {
        path.AddRectangle(r);
        return;
    }
    const float d = rad * 2.0f;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

Gdiplus::RectF ToGpRectF(const RECT& r) noexcept {
    return Gdiplus::RectF(
        static_cast<float>(r.left),
        static_cast<float>(r.top),
        static_cast<float>(r.right - r.left),
        static_cast<float>(r.bottom - r.top));
}

void FillRoundRectGp(Gdiplus::Graphics& g, const RECT& r, float radius,
    const Gdiplus::Color& fill, bool hasBorder = false,
    const Gdiplus::Color& border = Gdiplus::Color(0, 0, 0, 0), float borderWidth = 1.0f) {
    Gdiplus::GraphicsPath path;
    Gdiplus::RectF rf = ToGpRectF(r);
    if (hasBorder) {
        const float half = borderWidth * 0.5f;
        rf.X += half;
        rf.Y += half;
        rf.Width = std::max(0.0f, rf.Width - borderWidth);
        rf.Height = std::max(0.0f, rf.Height - borderWidth);
    }
    AddRoundedRectPath(path, rf, radius);
    Gdiplus::SolidBrush brush(fill);
    g.FillPath(&brush, &path);
    if (hasBorder) {
        Gdiplus::Pen pen(border, borderWidth);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        g.DrawPath(&pen, &path);
    }
}

enum class HitKind : std::uint8_t {
    None,
    DragArea,
    NavItem,
    CloseButton,
    PrevArrow,
    NextArrow,
    Dot,
    BackButton,
    PrimaryButton,
    ScrollTrack,
};

struct HitTarget {
    HitKind kind = HitKind::None;
    int index = -1;
};

struct CachedSlideImage {
    std::vector<std::uint8_t> pixels;
    int width = 0;
    int height = 0;
    int stride = 0;
    bool attempted = false;
};

struct OnboardingDialogState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    UINT dpi = 96u;
    UINT layoutDpi = 0u;
    int slideIndex = 0;
    bool closed = false;

    HitTarget hovered{};
    HitTarget pressed{};

    HFONT fontTitle = nullptr;
    HFONT fontHeading = nullptr;
    HFONT fontBody = nullptr;
    HFONT fontCompact = nullptr;
    HFONT fontCompactBold = nullptr;
    HFONT fontAux = nullptr;

    std::array<CachedSlideImage, kSlideCount> slides{};

    RECT railRect{};
    RECT headerDragRect{};
    RECT stageRect{};
    RECT closeRect{};
    RECT pagerPillRect{};
    RECT prevArrowRect{};
    RECT nextArrowRect{};
    std::array<RECT, kSlideCount> dotRects{};
    std::array<RECT, kSlideCount> navRects{};
    RECT copyRect{};
    RECT headingRect{};
    RECT bodyRect{};
    RECT scrollTrackRect{};
    RECT scrollThumbRect{};
    RECT backButtonRect{};
    RECT primaryButtonRect{};
    bool railVisible = false;
    bool pagerVisible = false;
    bool pageNumberVisible = false;
    int bodyTextHeight = 0;
    int bodyScroll = 0;
    int layoutSlide = -1;
    bool draggingScroll = false;
    int dragScrollY = 0;
    int dragScrollOffset = 0;
    int wheelRemainder = 0;

    int S(int dip) const noexcept {
        return MulDiv(dip, static_cast<int>(layoutDpi ? layoutDpi : (dpi ? dpi : 96u)), 96);
    }

    float SF(float dip) const noexcept {
        return dip * static_cast<float>(layoutDpi ? layoutDpi : (dpi ? dpi : 96u)) / 96.0f;
    }

    void ReleaseFonts() noexcept {
        for (HFONT* f : {&fontTitle, &fontHeading, &fontBody, &fontCompact, &fontCompactBold, &fontAux}) {
            if (*f) {
                DeleteObject(*f);
                *f = nullptr;
            }
        }
    }

    void EnsureFonts() noexcept {
        if (fontTitle) return;
        const auto makeFont = [&](int dip, int weight) -> HFONT {
            return CreateFontW(
                -S(dip), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                UiTypography::family);
        };
        fontTitle = makeFont(16, FW_SEMIBOLD);
        fontHeading = makeFont(17, FW_SEMIBOLD);
        fontBody = makeFont(13, FW_NORMAL);
        fontCompact = makeFont(13, FW_NORMAL);
        fontCompactBold = makeFont(13, FW_SEMIBOLD);
        fontAux = makeFont(12, FW_NORMAL);
    }

    void ReleaseSlides() noexcept {
        for (auto& s : slides) {
            s.pixels.clear();
            s.pixels.shrink_to_fit();
            s.width = 0;
            s.height = 0;
            s.stride = 0;
            s.attempted = false;
        }
    }

    void EnsureSlideImage(int index) noexcept {
        if (index < 0 || index >= static_cast<int>(slides.size())) return;
        auto& slot = slides[static_cast<std::size_t>(index)];
        if (slot.attempted) return;
        slot.attempted = true;

        const UINT resId = kOnboardingWelcomeSlides[static_cast<std::size_t>(index)].resourceId;
        HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(resId), RT_RCDATA);
        if (!res) return;
        const DWORD byteCount = SizeofResource(instance, res);
        HGLOBAL loaded = LoadResource(instance, res);
        if (!loaded || byteCount == 0u) return;
        const auto* bytes = static_cast<const std::uint8_t*>(LockResource(loaded));
        if (!bytes) return;

        int imgW = 0;
        int imgH = 0;
        if (!WebPGetInfo(bytes, static_cast<std::size_t>(byteCount), &imgW, &imgH) ||
            imgW <= 0 || imgH <= 0 || imgW > 4096 || imgH > 4096) {
            return;
        }

        const int stride = imgW * 4;
        const std::size_t bufBytes = static_cast<std::size_t>(stride) * static_cast<std::size_t>(imgH);
        try {
            slot.pixels.resize(bufBytes);
        } catch (...) {
            slot.pixels.clear();
            return;
        }
        if (!WebPDecodeBGRAInto(bytes, static_cast<std::size_t>(byteCount),
                slot.pixels.data(), bufBytes, stride)) {
            slot.pixels.clear();
            return;
        }
        slot.width = imgW;
        slot.height = imgH;
        slot.stride = stride;
    }

    int MeasureBody(HDC dc, int width) const noexcept {
        if (!dc || width <= 0) return S(54);
        const HGDIOBJ oldFont = SelectObject(dc, fontBody);
        RECT measured{0, 0, width, 0};
        DrawTextW(dc, kOnboardingWelcomeSlides[static_cast<std::size_t>(slideIndex)].description,
            -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, oldFont);
        return std::max(S(16), static_cast<int>(measured.bottom));
    }

    void UpdateScrollThumb() noexcept {
        const int viewport = static_cast<int>(bodyRect.bottom - bodyRect.top);
        const int trackHeight = static_cast<int>(scrollTrackRect.bottom - scrollTrackRect.top);
        const int maxScroll = std::max(0, bodyTextHeight - viewport);
        bodyScroll = std::clamp(bodyScroll, 0, maxScroll);
        scrollThumbRect = {};
        if (trackHeight <= 0 || maxScroll == 0) return;
        const int thumbHeight = std::min(trackHeight,
            std::max(S(16), MulDiv(trackHeight, viewport, bodyTextHeight)));
        const int thumbTop = static_cast<int>(scrollTrackRect.top) +
            MulDiv(trackHeight - thumbHeight, bodyScroll, maxScroll);
        scrollThumbRect = RECT{scrollTrackRect.left, thumbTop, scrollTrackRect.right, thumbTop + thumbHeight};
    }

    void ScrollBody(int offset) noexcept {
        bodyScroll = offset;
        UpdateScrollThumb();
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }

    void ComputeLayout(int clientW, int clientH, HDC dc = nullptr) noexcept {
        // Scale the dialog's metrics together on exceptionally small work areas.
        const UINT fittedDpi = OnboardingWelcomeLayoutDpi(dpi, clientW, clientH);
        if (layoutDpi != fittedDpi) {
            layoutDpi = fittedDpi;
            ReleaseFonts();
            EnsureFonts();
        }
        if (layoutSlide != slideIndex) {
            bodyScroll = 0;
            layoutSlide = slideIndex;
        }
        auto layout = BuildOnboardingWelcomeContentLayout(clientW, clientH, layoutDpi, 0);
        bodyTextHeight = MeasureBody(dc, layout.bodyMeasureWidth);
        layout = BuildOnboardingWelcomeContentLayout(clientW, clientH, layoutDpi, bodyTextHeight);
        railRect = layout.rail;
        stageRect = layout.stage;
        headingRect = layout.heading;
        bodyRect = layout.body;
        scrollTrackRect = layout.scrollTrack;
        closeRect = layout.close;
        backButtonRect = layout.back;
        primaryButtonRect = layout.primary;
        railVisible = layout.railVisible;
        pagerVisible = layout.pagerVisible;
        pageNumberVisible = layout.pageNumberVisible;
        copyRect = RECT{headingRect.left, headingRect.top, headingRect.left + layout.bodyMeasureWidth, bodyRect.bottom};
        headerDragRect = railVisible ? RECT{0, 0, railRect.right, S(86)} : RECT{};
        if (scrollTrackRect.bottom > scrollTrackRect.top)
            bodyTextHeight = MeasureBody(dc, static_cast<int>(bodyRect.right - bodyRect.left));
        UpdateScrollThumb();
        const int railW = static_cast<int>(railRect.right);

        // Left rail nav items
        int navY = S(86);
        const int navH = S(34);
        const int navGap = S(4);
        const int navPadX = S(14);
        for (int i = 0; i < kSlideCount; ++i) {
            navRects[static_cast<std::size_t>(i)] = railVisible
                ? RECT{navPadX, navY, railW - navPadX, navY + navH} : RECT{};
            navY += navH + navGap;
        }

        // Bottom-right pager pill inside image stage
        const int arrowW = S(22);
        const int activeDotW = S(18);
        const int dotSize = S(6);
        const int dotGap = S(5);
        const int totalDotsW = activeDotW + (kSlideCount - 1) * dotSize + (kSlideCount - 1) * dotGap;
        const int pillW = S(8) + arrowW + S(6) + totalDotsW + S(6) + arrowW + S(8);
        const int pillH = S(28);
        pagerPillRect = pagerVisible ? RECT{
            clientW - S(12) - pillW,
            stageRect.bottom - S(12) - pillH,
            clientW - S(12),
            stageRect.bottom - S(12),
        } : RECT{};
        const int py = pagerPillRect.top + (pillH - arrowW) / 2;
        prevArrowRect = pagerVisible ? RECT{pagerPillRect.left + S(7), py, pagerPillRect.left + S(7) + arrowW, py + arrowW} : RECT{};
        nextArrowRect = pagerVisible ? RECT{pagerPillRect.right - S(7) - arrowW, py, pagerPillRect.right - S(7), py + arrowW} : RECT{};

        int dx = (prevArrowRect.right + nextArrowRect.left - totalDotsW) / 2;
        const int dotCenterY = (pagerPillRect.top + pagerPillRect.bottom) / 2;
        for (int i = 0; i < kSlideCount; ++i) {
            const int w = (i == slideIndex) ? activeDotW : dotSize;
            dotRects[static_cast<std::size_t>(i)] = pagerVisible
                ? RECT{dx, dotCenterY - S(7), dx + w, dotCenterY + S(7)} : RECT{};
            dx += w + dotGap;
        }

    }

    HitTarget HitTest(POINT pt) const noexcept {
        if (PtInRect(&closeRect, pt)) return {HitKind::CloseButton, 0};
        if (PtInRect(&primaryButtonRect, pt)) return {HitKind::PrimaryButton, 0};
        if (slideIndex > 0 && PtInRect(&backButtonRect, pt)) return {HitKind::BackButton, 0};
        if (PtInRect(&scrollTrackRect, pt)) return {HitKind::ScrollTrack, 0};
        if (PtInRect(&prevArrowRect, pt)) return {HitKind::PrevArrow, 0};
        if (PtInRect(&nextArrowRect, pt)) return {HitKind::NextArrow, 0};
        for (int i = 0; i < kSlideCount; ++i) {
            if (PtInRect(&dotRects[static_cast<std::size_t>(i)], pt)) return {HitKind::Dot, i};
            if (PtInRect(&navRects[static_cast<std::size_t>(i)], pt)) return {HitKind::NavItem, i};
        }
        if (PtInRect(&headerDragRect, pt)) return {HitKind::DragArea, 0};
        return {};
    }
};

void PaintAppLogoGp(Gdiplus::Graphics& g, const RECT& box, float radius, float dpiScale) {
    FillRoundRectGp(g, box, radius, ToGpColor(UiPalette::kBrandAccent));
    const float bw = static_cast<float>(box.right - box.left);
    const float bh = static_cast<float>(box.bottom - box.top);
    const float cx = static_cast<float>(box.left) + bw * 0.45f;
    const float cy = static_cast<float>(box.top) + bh * 0.45f;
    const float r = bw * 0.23f;
    Gdiplus::Pen pen(Gdiplus::Color(255, 255, 255, 255), std::max(1.8f, 2.0f * dpiScale));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawEllipse(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f);
    g.DrawLine(&pen, cx + r * 0.72f, cy + r * 0.72f,
        static_cast<float>(box.right) - bw * 0.2f,
        static_cast<float>(box.bottom) - bh * 0.2f);
}

void PaintChevronGp(Gdiplus::Graphics& g, const RECT& r, bool isPrev,
    const Gdiplus::Color& color, float strokeWidth) {
    const float cx = static_cast<float>(r.left + r.right) * 0.5f;
    const float cy = static_cast<float>(r.top + r.bottom) * 0.5f;
    const float halfH = static_cast<float>(r.bottom - r.top) * 0.2f;
    const float halfW = halfH * 0.58f;
    Gdiplus::Pen pen(color, strokeWidth);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    const std::array<Gdiplus::PointF, 3> pts = isPrev
        ? std::array<Gdiplus::PointF, 3>{{
              {cx + halfW, cy - halfH},
              {cx - halfW, cy},
              {cx + halfW, cy + halfH},
          }}
        : std::array<Gdiplus::PointF, 3>{{
              {cx - halfW, cy - halfH},
              {cx + halfW, cy},
              {cx - halfW, cy + halfH},
          }};
    g.DrawLines(&pen, pts.data(), 3);
}

void PaintOnboardingDialog(HWND hwnd, OnboardingDialogState& state) {
    PAINTSTRUCT ps{};
    HDC screenDc = BeginPaint(hwnd, &ps);
    RECT client{};
    GetClientRect(hwnd, &client);
    const int w = std::max<int>(1, static_cast<int>(client.right - client.left));
    const int h = std::max<int>(1, static_cast<int>(client.bottom - client.top));
    state.EnsureFonts();
    state.ComputeLayout(w, h, screenDc);
    const float dpiScale = state.SF(1.0f);
    state.EnsureSlideImage(state.slideIndex);

    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP backBmp = CreateCompatibleBitmap(screenDc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, backBmp);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);

        // 1. Main white background & left rail
        Gdiplus::SolidBrush whiteBrush(ToGpColor(UiPalette::kSurfaceCard));
        g.FillRectangle(&whiteBrush, 0, 0, w, h);

        Gdiplus::SolidBrush railBrush(ToGpColor(UiPalette::kSurfacePanel));
        g.FillRectangle(&railBrush, 0, 0, state.railRect.right, h);

        // 2. Right showcase 16:9 image stage (full-bleed edge-to-edge)
        const auto& cached = state.slides[static_cast<std::size_t>(state.slideIndex)];
        const int stageW = state.stageRect.right - state.stageRect.left;
        const int stageH = state.stageRect.bottom - state.stageRect.top;
        if (stageW > 0 && stageH > 0) {
            Gdiplus::SolidBrush phBrush(ToGpColor(UiPalette::kGroupBg));
            g.FillRectangle(&phBrush, state.stageRect.left, state.stageRect.top, stageW, stageH);
        }
        if (!cached.pixels.empty() && cached.width > 0 && cached.height > 0 && stageW > 0 && stageH > 0) {
            Gdiplus::Bitmap srcBmp(
                cached.width, cached.height, cached.stride, PixelFormat32bppPARGB,
                const_cast<BYTE*>(cached.pixels.data()));
            const float scale = std::min(static_cast<float>(stageW) / static_cast<float>(cached.width),
                static_cast<float>(stageH) / static_cast<float>(cached.height));
            const float imageW = static_cast<float>(cached.width) * scale;
            const float imageH = static_cast<float>(cached.height) * scale;
            g.DrawImage(&srcBmp,
                Gdiplus::RectF(
                    static_cast<float>(state.stageRect.left) + (static_cast<float>(stageW) - imageW) * 0.5f,
                    static_cast<float>(state.stageRect.top) + (static_cast<float>(stageH) - imageH) * 0.5f,
                    imageW, imageH),
                0.0f, 0.0f,
                static_cast<float>(cached.width),
                static_cast<float>(cached.height),
                Gdiplus::UnitPixel);
        }

        // Subtle crisp dividers
        Gdiplus::Pen divPen(ToGpColor(UiPalette::kDivider), 1.0f);
        if (state.railVisible) {
            g.DrawLine(&divPen,
                static_cast<float>(state.railRect.right) - 0.5f, 0.0f,
                static_cast<float>(state.railRect.right) - 0.5f, static_cast<float>(h));
        }
        if (stageH > 0) {
            g.DrawLine(&divPen,
                static_cast<float>(state.stageRect.left), static_cast<float>(state.stageRect.bottom) - 0.5f,
                static_cast<float>(state.stageRect.right), static_cast<float>(state.stageRect.bottom) - 0.5f);
        }

        // 3. Left rail brand logo
        const int logoSize = state.S(24);
        RECT logoBox{state.S(18), state.S(24), state.S(18) + logoSize, state.S(24) + logoSize};
        if (state.railVisible) PaintAppLogoGp(g, logoBox, state.SF(6.0f), dpiScale);

        // 4. Left rail nav pill backgrounds & circular number badges
        for (int i = 0; state.railVisible && i < kSlideCount; ++i) {
            const RECT& nr = state.navRects[static_cast<std::size_t>(i)];
            const bool active = (i == state.slideIndex);
            const bool hovered = (state.hovered.kind == HitKind::NavItem && state.hovered.index == i);
            if (active) {
                FillRoundRectGp(g, nr, state.SF(8.0f),
                    ToGpColor(UiPalette::kBrandLightFill), true,
                    ToGpColor(UiPalette::kBrandLightBorder), std::max(1.0f, dpiScale));
            } else if (hovered) {
                FillRoundRectGp(g, nr, state.SF(8.0f), ToGpColor(UiPalette::kBrandHoverFill));
            }

            const int badgeSize = state.S(18);
            const int bx = nr.left + state.S(10);
            const int by = (nr.top + nr.bottom - badgeSize) / 2;
            RECT badgeR{bx, by, bx + badgeSize, by + badgeSize};
            FillRoundRectGp(g, badgeR, static_cast<float>(badgeSize) * 0.5f,
                active ? ToGpColor(UiPalette::kPrimarySubmit) : ToGpColor(UiPalette::kDivider));
        }

        // 5. Top-right circular close button (×)
        const bool closeHover = (state.hovered.kind == HitKind::CloseButton);
        const bool closePress = (state.pressed.kind == HitKind::CloseButton && closeHover);
        FillRoundRectGp(g, state.closeRect,
            static_cast<float>(state.closeRect.bottom - state.closeRect.top) * 0.5f,
            closePress ? ToGpColor(UiPalette::kBrandPressedFill)
                       : (closeHover ? ToGpColor(UiPalette::kBrandHoverFill) : Gdiplus::Color(242, 255, 255, 255)),
            true,
            closeHover ? ToGpColor(UiPalette::kBrandLightBorder) : ToGpColor(UiPalette::kDivider),
            std::max(1.0f, dpiScale));
        {
            const float cx = static_cast<float>(state.closeRect.left + state.closeRect.right) * 0.5f;
            const float cy = static_cast<float>(state.closeRect.top + state.closeRect.bottom) * 0.5f;
            const float arm = state.SF(4.6f);
            Gdiplus::Pen xPen(
                closeHover ? ToGpColor(UiPalette::kBrandLightText) : ToGpColor(UiPalette::kNeutralIcon),
                std::max(1.6f, 1.7f * dpiScale));
            xPen.SetStartCap(Gdiplus::LineCapRound);
            xPen.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLine(&xPen, cx - arm, cy - arm, cx + arm, cy + arm);
            g.DrawLine(&xPen, cx + arm, cy - arm, cx - arm, cy + arm);
        }

        // 6. Floating anti-aliased pager pill (< dots >)
        if (state.pagerVisible) {
        FillRoundRectGp(g, state.pagerPillRect,
            static_cast<float>(state.pagerPillRect.bottom - state.pagerPillRect.top) * 0.5f,
            Gdiplus::Color(242, 252, 252, 253), true,
            ToGpColor(UiPalette::kDivider), std::max(1.0f, dpiScale));
        const bool prevHover = (state.hovered.kind == HitKind::PrevArrow && state.slideIndex > 0);
        const bool nextHover = (state.hovered.kind == HitKind::NextArrow && state.slideIndex < kSlideCount - 1);
        if (prevHover) {
            FillRoundRectGp(g, state.prevArrowRect,
                static_cast<float>(state.prevArrowRect.bottom - state.prevArrowRect.top) * 0.5f,
                ToGpColor(UiPalette::kBrandHoverFill));
        }
        if (nextHover) {
            FillRoundRectGp(g, state.nextArrowRect,
                static_cast<float>(state.nextArrowRect.bottom - state.nextArrowRect.top) * 0.5f,
                ToGpColor(UiPalette::kBrandHoverFill));
        }
        PaintChevronGp(g, state.prevArrowRect, true,
            state.slideIndex == 0 ? ToGpColor(UiPalette::kTextDisabled)
                : (prevHover ? ToGpColor(UiPalette::kBrandLightText) : ToGpColor(UiPalette::kNeutralIcon)),
            std::max(1.5f, 1.6f * dpiScale));
        PaintChevronGp(g, state.nextArrowRect, false,
            state.slideIndex == kSlideCount - 1 ? ToGpColor(UiPalette::kTextDisabled)
                : (nextHover ? ToGpColor(UiPalette::kBrandLightText) : ToGpColor(UiPalette::kNeutralIcon)),
            std::max(1.5f, 1.6f * dpiScale));

        const float dotH = state.SF(6.0f);
        for (int i = 0; i < kSlideCount; ++i) {
            const RECT& dr = state.dotRects[static_cast<std::size_t>(i)];
            const float cy = static_cast<float>(dr.top + dr.bottom) * 0.5f;
            Gdiplus::RectF dotRf(static_cast<float>(dr.left), cy - dotH * 0.5f,
                static_cast<float>(dr.right - dr.left), dotH);
            const bool active = (i == state.slideIndex);
            const bool dotHover = (state.hovered.kind == HitKind::Dot && state.hovered.index == i);
            Gdiplus::GraphicsPath dp;
            AddRoundedRectPath(dp, dotRf, dotH * 0.5f);
            Gdiplus::SolidBrush db(active ? ToGpColor(UiPalette::kPrimarySubmit)
                : (dotHover ? ToGpColor(UiPalette::kBrandAccent) : ToGpColor(UiPalette::kControlBorder)));
            g.FillPath(&db, &dp);
        }
        }

        if (state.scrollTrackRect.bottom > state.scrollTrackRect.top) {
            FillRoundRectGp(g, state.scrollTrackRect, state.SF(4.0f), ToGpColor(UiPalette::kGroupBg));
            FillRoundRectGp(g, state.scrollThumbRect, state.SF(4.0f), ToGpColor(UiPalette::kControlBorder));
        }

        // 7. Footer buttons (anti-aliased)
        if (state.slideIndex > 0) {
            const bool bHover = (state.hovered.kind == HitKind::BackButton);
            const bool bPress = (state.pressed.kind == HitKind::BackButton && bHover);
            FillRoundRectGp(g, state.backButtonRect, state.SF(8.0f),
                bPress ? ToGpColor(UiPalette::kBrandPressedFill)
                       : (bHover ? ToGpColor(UiPalette::kBrandHoverFill) : ToGpColor(UiPalette::kSurfaceCard)),
                true,
                bHover ? ToGpColor(UiPalette::kBrandLightBorder) : ToGpColor(UiPalette::kControlBorder),
                std::max(1.0f, dpiScale));
        }
        const bool pHover = (state.hovered.kind == HitKind::PrimaryButton);
        const bool pPress = (state.pressed.kind == HitKind::PrimaryButton && pHover);
        FillRoundRectGp(g, state.primaryButtonRect, state.SF(8.0f),
            pPress ? ToGpColor(UiPalette::kPrimarySubmitPress)
                   : (pHover ? ToGpColor(UiPalette::kPrimarySubmitHover) : ToGpColor(UiPalette::kPrimarySubmit)));
    }

    // Crisp Windows ClearType text layer on top of flushed GDI+ shapes
    SetBkMode(memDc, TRANSPARENT);
    if (state.railVisible) {
    const int logoRight = state.S(18) + state.S(24);
    SelectObject(memDc, state.fontTitle);
    SetTextColor(memDc, ToColorRef(UiPalette::kTextPrimary));
    RECT titleR{logoRight + state.S(8), state.S(22), state.railRect.right - state.S(12), state.S(50)};
    DrawTextW(memDc, L"欢迎使用 Qiewer", -1, &titleR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(memDc, state.fontAux);
    SetTextColor(memDc, ToColorRef(UiPalette::kTextSecondary));
    RECT subR{logoRight + state.S(8), state.S(48), state.railRect.right - state.S(12), state.S(68)};
    DrawTextW(memDc, L"不止是秒开看图", -1, &subR, DT_LEFT | DT_TOP | DT_SINGLELINE);

    for (int i = 0; i < kSlideCount; ++i) {
        const RECT& nr = state.navRects[static_cast<std::size_t>(i)];
        const bool active = (i == state.slideIndex);
        const bool hovered = (state.hovered.kind == HitKind::NavItem && state.hovered.index == i);
        const int badgeSize = state.S(18);
        const int bx = nr.left + state.S(10);
        const int by = (nr.top + nr.bottom - badgeSize) / 2;
        RECT badgeR{bx, by, bx + badgeSize, by + badgeSize};
        SelectObject(memDc, state.fontAux);
        SetTextColor(memDc, active ? RGB(255, 255, 255) : ToColorRef(UiPalette::kNeutralIcon));
        const std::wstring numStr = std::to_wstring(i + 1);
        DrawTextW(memDc, numStr.c_str(), -1, &badgeR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(memDc, active ? state.fontCompactBold : state.fontCompact);
        SetTextColor(memDc, (active || hovered)
            ? ToColorRef(UiPalette::kBrandLightText)
            : ToColorRef(UiPalette::kNeutralIcon));
        RECT labelR{badgeR.right + state.S(8), nr.top, nr.right - state.S(8), nr.bottom};
        DrawTextW(memDc, kOnboardingWelcomeSlides[static_cast<std::size_t>(i)].navTitle, -1,
            &labelR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    }

    const auto& slide = kOnboardingWelcomeSlides[static_cast<std::size_t>(state.slideIndex)];
    RECT headingR = state.headingRect;
    SelectObject(memDc, h < state.S(110) ? state.fontCompactBold : state.fontHeading);
    SetTextColor(memDc, ToColorRef(UiPalette::kTextPrimary));
    DrawTextW(memDc, slide.heading, -1, &headingR, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    RECT descR{state.bodyRect.left, state.bodyRect.top - state.bodyScroll, state.bodyRect.right,
        state.bodyRect.top - state.bodyScroll + state.bodyTextHeight};
    SelectObject(memDc, state.fontBody);
    SetTextColor(memDc, ToColorRef(UiPalette::kTextSecondary));
    const int savedDc = SaveDC(memDc);
    IntersectClipRect(memDc, state.bodyRect.left, state.bodyRect.top, state.bodyRect.right, state.bodyRect.bottom);
    DrawTextW(memDc, slide.description, -1, &descR, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    RestoreDC(memDc, savedDc);

    SelectObject(memDc, state.fontAux);
    SetTextColor(memDc, ToColorRef(UiPalette::kTextSecondary));
    const std::wstring pageText = std::to_wstring(state.slideIndex + 1) + L" / " + std::to_wstring(kSlideCount);
    RECT pageR{state.copyRect.left, state.primaryButtonRect.top, state.copyRect.left + state.S(80), state.primaryButtonRect.bottom};
    if (state.pageNumberVisible)
        DrawTextW(memDc, pageText.c_str(), -1, &pageR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (state.slideIndex > 0) {
        const bool bHover = (state.hovered.kind == HitKind::BackButton);
        SelectObject(memDc, state.fontCompactBold);
        SetTextColor(memDc, bHover ? ToColorRef(UiPalette::kBrandLightText) : ToColorRef(UiPalette::kTextPrimary));
        RECT br = state.backButtonRect;
        DrawTextW(memDc, L"上一页", -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(memDc, state.fontCompactBold);
    SetTextColor(memDc, RGB(255, 255, 255));
    RECT pr = state.primaryButtonRect;
    DrawTextW(memDc, state.slideIndex == kSlideCount - 1 ? L"开始使用" : L"下一个", -1, &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    BitBlt(screenDc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(backBmp);
    DeleteDC(memDc);
    EndPaint(hwnd, &ps);
}

void HandleOnboardingClick(OnboardingDialogState& state, HitTarget target) {
    switch (target.kind) {
    case HitKind::CloseButton:
        state.closed = true;
        DestroyWindow(state.hwnd);
        break;
    case HitKind::NavItem:
    case HitKind::Dot:
        if (target.index >= 0 && target.index < kSlideCount && target.index != state.slideIndex) {
            state.slideIndex = target.index;
            InvalidateRect(state.hwnd, nullptr, FALSE);
        }
        break;
    case HitKind::PrevArrow:
    case HitKind::BackButton:
        if (state.slideIndex > 0) {
            --state.slideIndex;
            InvalidateRect(state.hwnd, nullptr, FALSE);
        }
        break;
    case HitKind::NextArrow:
        if (state.slideIndex < kSlideCount - 1) {
            ++state.slideIndex;
            InvalidateRect(state.hwnd, nullptr, FALSE);
        }
        break;
    case HitKind::PrimaryButton:
        if (state.slideIndex < kSlideCount - 1) {
            ++state.slideIndex;
            InvalidateRect(state.hwnd, nullptr, FALSE);
        } else {
            state.closed = true;
            DestroyWindow(state.hwnd);
        }
        break;
    default:
        break;
    }
}

LRESULT CALLBACK OnboardingWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<OnboardingDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<OnboardingDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        if (state) state->hwnd = hwnd;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(hwnd, message, wParam, lParam);

    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintOnboardingDialog(hwnd, *state);
        return 0;
    case WM_DPICHANGED: {
        state->dpi = std::max<UINT>(96u, LOWORD(wParam));
        state->ReleaseFonts();
        state->EnsureFonts();
        const RECT suggested = *reinterpret_cast<const RECT*>(lParam);
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        const HMONITOR nearest = MonitorFromRect(&suggested, MONITOR_DEFAULTTONEAREST);
        if (GetMonitorInfoW(nearest, &monitor)) {
            const int w = std::min(static_cast<int>(suggested.right - suggested.left),
                static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
            const int h = std::min(static_cast<int>(suggested.bottom - suggested.top),
                static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
            const int x = std::clamp(static_cast<int>(suggested.left), static_cast<int>(monitor.rcWork.left),
                static_cast<int>(monitor.rcWork.right) - w);
            const int y = std::clamp(static_cast<int>(suggested.top), static_cast<int>(monitor.rcWork.top),
                static_cast<int>(monitor.rcWork.bottom) - h);
            SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (state->scrollTrackRect.bottom > state->scrollTrackRect.top) {
            state->wheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
            const int steps = state->wheelRemainder / WHEEL_DELTA;
            state->wheelRemainder %= WHEEL_DELTA;
            if (steps != 0) state->ScrollBody(state->bodyScroll - steps * state->S(40));
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (state->draggingScroll) {
            const int travel = static_cast<int>((state->scrollTrackRect.bottom - state->scrollTrackRect.top) -
                (state->scrollThumbRect.bottom - state->scrollThumbRect.top));
            const int maxScroll = std::max(0, state->bodyTextHeight -
                static_cast<int>(state->bodyRect.bottom - state->bodyRect.top));
            if (travel > 0) state->ScrollBody(state->dragScrollOffset +
                MulDiv(pt.y - state->dragScrollY, maxScroll, travel));
            return 0;
        }
        const HitTarget next = state->HitTest(pt);
        if (next.kind != state->hovered.kind || next.index != state->hovered.index) {
            state->hovered = next;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (state->hovered.kind != HitKind::None) {
            state->hovered = {};
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            const bool hand = state->hovered.kind == HitKind::CloseButton ||
                state->hovered.kind == HitKind::NavItem ||
                state->hovered.kind == HitKind::Dot ||
                state->hovered.kind == HitKind::PrimaryButton ||
                state->hovered.kind == HitKind::ScrollTrack ||
                (state->hovered.kind == HitKind::BackButton && state->slideIndex > 0) ||
                (state->hovered.kind == HitKind::PrevArrow && state->slideIndex > 0) ||
                (state->hovered.kind == HitKind::NextArrow && state->slideIndex < kSlideCount - 1);
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const HitTarget hit = state->HitTest(pt);
        if (hit.kind == HitKind::ScrollTrack) {
            if (PtInRect(&state->scrollThumbRect, pt)) {
                state->draggingScroll = true;
                state->dragScrollY = pt.y;
                state->dragScrollOffset = state->bodyScroll;
                SetCapture(hwnd);
            } else {
                const int page = static_cast<int>(state->bodyRect.bottom - state->bodyRect.top);
                state->ScrollBody(state->bodyScroll + (pt.y < state->scrollThumbRect.top ? -page : page));
            }
            return 0;
        }
        if (hit.kind == HitKind::DragArea) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        state->pressed = hit;
        if (hit.kind != HitKind::None) {
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (state->draggingScroll) {
            state->draggingScroll = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            return 0;
        }
        // Capture pressed target BEFORE ReleaseCapture() because ReleaseCapture()
        // synchronously dispatches WM_CAPTURECHANGED which clears state->pressed.
        const HitTarget down = state->pressed;
        state->pressed = {};
        if (GetCapture() == hwnd) ReleaseCapture();
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const HitTarget hit = state->HitTest(pt);
        if (hit.kind != HitKind::None && hit.kind == down.kind && hit.index == down.index) {
            HandleOnboardingClick(*state, hit);
        } else {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        state->draggingScroll = false;
        if (state->pressed.kind != HitKind::None) {
            state->pressed = {};
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if ((wParam == VK_PRIOR || wParam == VK_NEXT) &&
            state->scrollTrackRect.bottom > state->scrollTrackRect.top) {
            const int page = static_cast<int>(state->bodyRect.bottom - state->bodyRect.top);
            state->ScrollBody(state->bodyScroll + (wParam == VK_PRIOR ? -page : page));
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            state->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (wParam == VK_RIGHT || wParam == VK_DOWN) {
            if (state->slideIndex < kSlideCount - 1) {
                ++state->slideIndex;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (wParam == VK_LEFT || wParam == VK_UP) {
            if (state->slideIndex > 0) {
                --state->slideIndex;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (wParam == VK_RETURN) {
            HandleOnboardingClick(*state, {HitKind::PrimaryButton, 0});
            return 0;
        }
        return 0;
    case WM_CLOSE:
        state->closed = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        state->ReleaseSlides();
        state->ReleaseFonts();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        state->hwnd = nullptr;
        state->closed = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace

bool ShowOnboardingWelcomeDialog(HWND owner, HINSTANCE instance) {
    ULONG_PTR gdiplusToken = 0u;
    Gdiplus::GdiplusStartupInput gdipInput;
    const bool gdipReady =
        Gdiplus::GdiplusStartup(&gdiplusToken, &gdipInput, nullptr) == Gdiplus::Ok;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = OnboardingWndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kOnboardingClassName;
    RegisterClassExW(&wc);

    OnboardingDialogState state{};
    state.owner = owner;
    state.instance = instance;
    state.dpi = owner ? std::max<UINT>(96u, GetDpiForWindow(owner)) : 96u;

    const int desiredW = state.S(kDialogWidthDip);
    const int desiredH = state.S(kDialogHeightDip);

    RECT ownerRect{};
    if (owner && IsWindow(owner)) GetWindowRect(owner, &ownerRect);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    const HMONITOR nearest = owner ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST)
                                   : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(nearest, &monitor)) monitor.rcWork = ownerRect;

    const int workW = std::max(1, static_cast<int>(monitor.rcWork.right - monitor.rcWork.left) - state.S(24));
    const int workH = std::max(1, static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top) - state.S(24));
    const int winW = std::min(desiredW, workW);
    const int winH = std::min(desiredH, workH);

    const int baseLeft = (ownerRect.right > ownerRect.left) ? ownerRect.left : monitor.rcWork.left;
    const int baseTop = (ownerRect.bottom > ownerRect.top) ? ownerRect.top : monitor.rcWork.top;
    const int baseW = (ownerRect.right > ownerRect.left) ? (ownerRect.right - ownerRect.left)
                                                         : (monitor.rcWork.right - monitor.rcWork.left);
    const int baseH = (ownerRect.bottom > ownerRect.top) ? (ownerRect.bottom - ownerRect.top)
                                                         : (monitor.rcWork.bottom - monitor.rcWork.top);
    const int x = std::clamp(baseLeft + (baseW - winW) / 2,
        static_cast<int>(monitor.rcWork.left),
        std::max(static_cast<int>(monitor.rcWork.left), static_cast<int>(monitor.rcWork.right) - winW));
    const int y = std::clamp(baseTop + (baseH - winH) / 2,
        static_cast<int>(monitor.rcWork.top),
        std::max(static_cast<int>(monitor.rcWork.top), static_cast<int>(monitor.rcWork.bottom) - winH));

    // Pre-decode slide 1 and fonts BEFORE creating/showing windows so the
    // very first presented frame is already complete (no blank box flash).
    state.EnsureFonts();
    state.EnsureSlideImage(0);
    state.ComputeLayout(winW, winH);

    // Translucent black backdrop covering the owner window behind the welcome dialog.
    HWND dimHwnd = nullptr;
    constexpr DWORD kDwmwaWindowCornerPreference = 33u;
    constexpr DWORD kDwmwaBorderColor = 34u;
    constexpr DWORD kDwmwcpRound = 2u;
    constexpr DWORD kDwmwaExtendedFrameBounds = 9u;
    constexpr DWORD kDwmwaCloak = 13u;
    if (owner && IsWindow(owner) && IsWindowVisible(owner)) {
        WNDCLASSEXW dimWc{};
        dimWc.cbSize = sizeof(dimWc);
        dimWc.lpfnWndProc = DefWindowProcW;
        dimWc.hInstance = instance;
        dimWc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        dimWc.lpszClassName = kOnboardingDimClassName;
        RegisterClassExW(&dimWc);

        RECT dimRect = ownerRect;
        if (FAILED(DwmGetWindowAttribute(owner, kDwmwaExtendedFrameBounds, &dimRect, sizeof(dimRect)))) {
            GetWindowRect(owner, &dimRect);
        }
        const int dw = std::max(0, static_cast<int>(dimRect.right - dimRect.left));
        const int dh = std::max(0, static_cast<int>(dimRect.bottom - dimRect.top));
        if (dw > 0 && dh > 0) {
            dimHwnd = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_NOACTIVATE,
                kOnboardingDimClassName,
                L"",
                WS_POPUP,
                dimRect.left, dimRect.top, dw, dh,
                owner, nullptr, instance, nullptr);
            if (dimHwnd) {
                SetLayeredWindowAttributes(dimHwnd, 0, 128u, LWA_ALPHA);
                if (!IsZoomed(owner)) {
                    const DWORD dimCorner = kDwmwcpRound;
                    (void)DwmSetWindowAttribute(dimHwnd, kDwmwaWindowCornerPreference, &dimCorner, sizeof(dimCorner));
                }
            }
        }
    }

    // Create the popup BEFORE disabling owner (matches save_copy_dialog.cpp).
    // Owned by dimHwnd when present so Z-order is strictly owner < dimHwnd < welcomeDlg.
    HWND hwnd = CreateWindowExW(
        0u,
        kOnboardingClassName,
        L"欢迎使用 Qiewer",
        WS_POPUP | WS_CLIPCHILDREN,
        x, y, winW, winH,
        dimHwnd ? dimHwnd : owner, nullptr, instance, &state);
    if (!hwnd) {
        if (dimHwnd && IsWindow(dimHwnd)) DestroyWindow(dimHwnd);
        if (gdipReady) Gdiplus::GdiplusShutdown(gdiplusToken);
        return false;
    }

    // Windows 11 single smooth rounded border + native shadow
    const DWORD cornerPref = kDwmwcpRound;
    (void)DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &cornerPref, sizeof(cornerPref));
    const COLORREF borderCol = ToColorRef(UiPalette::kShellBorder);
    (void)DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &borderCol, sizeof(borderCol));

    // Cloak the popup while painting its complete first frame into DWM so the
    // dialog frame and its image/text contents appear atomically together.
    const BOOL cloakOn = TRUE;
    const BOOL cloakOff = FALSE;
    const HRESULT cloakHr = DwmSetWindowAttribute(hwnd, kDwmwaCloak, &cloakOn, sizeof(cloakOn));

    const bool ownerWasEnabled = owner && IsWindow(owner) && IsWindowEnabled(owner);
    if (ownerWasEnabled) EnableWindow(owner, FALSE);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    DwmFlush();
    if (dimHwnd && IsWindow(dimHwnd)) ShowWindow(dimHwnd, SW_SHOWNOACTIVATE);
    if (SUCCEEDED(cloakHr)) {
        (void)DwmSetWindowAttribute(hwnd, kDwmwaCloak, &cloakOff, sizeof(cloakOff));
    }
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(hwnd);

    MSG message{};
    while (!state.closed) {
        const BOOL ret = GetMessageW(&message, nullptr, 0, 0);
        if (ret == 0) {
            if (IsWindow(hwnd)) DestroyWindow(hwnd);
            PostQuitMessage(static_cast<int>(message.wParam));
            break;
        }
        if (ret < 0) break;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (dimHwnd && IsWindow(dimHwnd)) DestroyWindow(dimHwnd);
    if (ownerWasEnabled && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
        SetFocus(owner);
    }
    if (gdipReady) Gdiplus::GdiplusShutdown(gdiplusToken);
    return true;
}

}  // namespace fasticc
