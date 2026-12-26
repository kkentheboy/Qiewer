#pragma once

#include <windows.h>
#include <algorithm>

namespace fasticc {

// Stateless geometry for the welcome dialog. Text measurement is supplied by
// the window, which owns the fonts and the currently displayed slide.
inline UINT OnboardingWelcomeLayoutDpi(UINT dpi, int width, int height) noexcept {
    return std::max<UINT>(48u, std::min({dpi ? dpi : 96u,
        static_cast<UINT>(std::max(1, width) * 96 / 140),
        static_cast<UINT>(std::max(1, height) * 96 / 100)}));
}

inline int OnboardingWelcomeScale(int dip, UINT dpi) noexcept {
    return MulDiv(dip, static_cast<int>(dpi ? dpi : 96u), 96);
}

struct OnboardingWelcomeContentLayout {
    RECT rail{};
    RECT stage{};
    RECT heading{};
    RECT body{};
    RECT scrollTrack{};
    RECT close{};
    RECT back{};
    RECT primary{};
    int bodyMeasureWidth = 0;
    bool railVisible = false;
    bool pagerVisible = false;
    bool pageNumberVisible = false;
};

inline OnboardingWelcomeContentLayout BuildOnboardingWelcomeContentLayout(
    int width, int height, UINT dpi, int measuredBodyHeight) noexcept {
    const auto s = [dpi](int dip) { return OnboardingWelcomeScale(dip, dpi); };
    OnboardingWelcomeContentLayout out{};
    out.railVisible = width >= s(580) && height >= s(352);
    const int railW = out.railVisible ? s(228) : 0;
    out.rail = RECT{0, 0, railW, height};

    const bool narrow = width < s(300);
    const bool compactHeight = height < s(180);
    const bool veryShort = height < s(110);
    const int inset = std::min(s(narrow ? 8 : 24), std::max(0, width / 8));
    const int buttonH = std::min(s(veryShort ? 20 : (compactHeight ? 26 : 32)), std::max(1, height / 3));
    const int buttonBottom = std::max(buttonH, height - s(veryShort ? 2 : (compactHeight ? 4 : (narrow ? 8 : 18))));
    const int buttonGap = s(narrow ? 6 : 10);
    const int primaryW = std::min(s(104), std::max(1, (width - 2 * inset - buttonGap) * 4 / 7));
    const int backW = std::min(s(78), std::max(1, width - 2 * inset - buttonGap - primaryW));
    out.primary = RECT{width - inset - primaryW, buttonBottom - buttonH, width - inset, buttonBottom};
    out.back = RECT{out.primary.left - buttonGap - backW, buttonBottom - buttonH,
        out.primary.left - buttonGap, buttonBottom};

    const int copyLeft = railW + inset;
    const int copyRight = std::max(copyLeft + 1, width - inset);
    out.bodyMeasureWidth = copyRight - copyLeft;
    const int copyBottom = std::max(0, static_cast<int>(out.primary.top) - s(veryShort ? 2 : (compactHeight ? 4 : 10)));
    const int headingH = s(veryShort ? 18 : (compactHeight ? 20 : 26));
    const int headingGap = s(veryShort ? 1 : (compactHeight ? 2 : 4));
    const int topGap = s(veryShort ? 2 : (compactHeight ? 4 : 12));
    const int available = std::max(0, copyBottom - topGap - headingH - headingGap - s(16));
    const int minStage = height >= s(240) ? s(80) : 0;
    const int stageH = std::clamp(copyBottom - topGap - headingH - headingGap - measuredBodyHeight,
        std::min(minStage, available), available);
    const int imageH = stageH >= s(52) ? std::min(s(348), stageH) : 0;
    out.stage = RECT{railW, 0, width, imageH};
    out.heading = RECT{copyLeft, imageH + topGap, copyRight, imageH + topGap + headingH};
    out.body = RECT{copyLeft, out.heading.bottom + headingGap, copyRight, copyBottom};
    if (measuredBodyHeight > out.body.bottom - out.body.top && out.body.bottom > out.body.top) {
        const int trackW = std::min(s(10), std::max(1, (copyRight - copyLeft) / 8));
        out.scrollTrack = RECT{copyRight - trackW, out.body.top, copyRight, out.body.bottom};
        out.body.right = std::max(out.body.left + 1, out.scrollTrack.left - s(4));
    }

    const int closeSize = std::min(s(veryShort ? 18 : (compactHeight ? 22 : 28)), std::max(1, width / 5));
    const int closeInset = s(veryShort ? 2 : (compactHeight ? 4 : 12));
    out.close = RECT{width - closeInset - closeSize, closeInset, width - closeInset, closeInset + closeSize};
    if (!imageH) out.heading.right = std::max(static_cast<int>(out.heading.left) + 1,
        std::min(static_cast<int>(out.heading.right), static_cast<int>(out.close.left) - s(4)));
    out.pageNumberVisible = out.back.left - copyLeft >= s(86);
    out.pagerVisible = imageH >= s(86) && width - railW >= s(160);
    return out;
}

} // namespace fasticc
