#pragma once

#include <algorithm>
#include <cstdint>

namespace fasticc {

struct UiRgb {
    std::uint8_t r = 0u;
    std::uint8_t g = 0u;
    std::uint8_t b = 0u;

    constexpr float Rf() const noexcept { return static_cast<float>(r) / 255.0f; }
    constexpr float Gf() const noexcept { return static_cast<float>(g) / 255.0f; }
    constexpr float Bf() const noexcept { return static_cast<float>(b) / 255.0f; }
};

// Shared presentation palette. Tool and focus accents use the brand hue;
// file badges, pixels and semantic feedback retain their own contracts.
struct UiPalette {
    // Brand & Primary Submit (Amber)
    static constexpr UiRgb kBrandAccent{0xB5, 0x73, 0x35};         // #B57335
    static constexpr UiRgb kPrimarySubmit{0x96, 0x5B, 0x28};       // #965B28
    static constexpr UiRgb kPrimarySubmitHover{0x9E, 0x62, 0x2B};  // #9E622B
    static constexpr UiRgb kPrimarySubmitPress{0x83, 0x4C, 0x21};  // #834C21
    static constexpr UiRgb kPrimarySubmitDisabled{0xDF, 0xCC, 0xB8};

    // Shared brand-light roles. The tool roles below alias these values.
    static constexpr UiRgb kBrandLightFill{0xFB, 0xF4, 0xEC};
    static constexpr UiRgb kBrandLightBorder{0xE7, 0xCE, 0xB2};
    static constexpr UiRgb kBrandLightText{0x8F, 0x54, 0x20};
    static constexpr UiRgb kBrandHoverFill{0xF8, 0xEE, 0xE3};
    static constexpr UiRgb kBrandPressedFill{0xF0, 0xDF, 0xCC};

    // Tool / Mode / Toggle Accent
    static constexpr UiRgb kToolAccent = kPrimarySubmit;
    static constexpr UiRgb kToolSelectedFill = kBrandLightFill;
    static constexpr UiRgb kToolSelectedHover = kBrandHoverFill;
    static constexpr UiRgb kToolSelectedPress = kBrandPressedFill;
    static constexpr UiRgb kToolSelectedBorder = kBrandLightBorder;
    static constexpr UiRgb kToolSelectedText = kBrandLightText;

    // v2.1 neutral and interaction roles.
    static constexpr UiRgb kNeutralText{0x33, 0x33, 0x38};
    static constexpr UiRgb kNeutralIcon{0x52, 0x52, 0x5B};
    static constexpr UiRgb kNeutralSecondary{0x66, 0x66, 0x6E};
    static constexpr UiRgb kNeutralDisabled{0xA1, 0xA1, 0xAA};

    // Toolbar Optical Spec (O-03): neutral glyphs, warm hover/press/selected
    static constexpr UiRgb kToolbarHoverFill{0xF8, 0xEE, 0xE3};    // #F8EEE3
    static constexpr UiRgb kToolbarPressFill{0xF0, 0xDF, 0xCC};    // #F0DFCC
    static constexpr UiRgb kToolbarSelectedFill{0xFB, 0xF4, 0xEC}; // #FBF4EC
    static constexpr UiRgb kToolbarSelectedBorder{0xE7, 0xCE, 0xB2}; // #E7CEB2
    static constexpr UiRgb kToolbarIconNeutral{0x52, 0x52, 0x5B};  // #52525B
    static constexpr UiRgb kToolbarIconDisabled{0xA1, 0xA1, 0xAA}; // #A1A1AA

    // Surfaces & Text
    static constexpr UiRgb kSurfacePanel{0xF6, 0xF6, 0xF6};        // #F6F6F6
    static constexpr UiRgb kSurfaceCard{0xFF, 0xFF, 0xFF};         // #FFFFFF
    static constexpr UiRgb kTextPrimary = kNeutralText;
    static constexpr UiRgb kTextSecondary = kNeutralSecondary;
    static constexpr UiRgb kTextMuted = kNeutralSecondary;
    static constexpr UiRgb kTextDisabled = kNeutralDisabled;
    static constexpr UiRgb kControlBorder{0xD0, 0xD0, 0xD4};

    // Neutrals & Dividers
    static constexpr UiRgb kGroupBg{0xEA, 0xEA, 0xEC};
    static constexpr UiRgb kQuietControlFill{0xF1, 0xF1, 0xF2};
    static constexpr UiRgb kQuietControlHover = kBrandHoverFill;
    static constexpr UiRgb kQuietControlPress = kBrandPressedFill;
    static constexpr UiRgb kDivider{0xE0, 0xE0, 0xE2};
    static constexpr UiRgb kShellBorder{0xCD, 0xCD, 0xCD};         // #CDCDCD
    static constexpr UiRgb kProgressTrack{0xDC, 0xDC, 0xDF};
    static constexpr UiRgb kTableHeaderBg{0xF6, 0xF6, 0xF6};

    // Feedback
    static constexpr UiRgb kFeedbackSuccess{0x29, 0x6E, 0x4D};     // #296E4D
    static constexpr UiRgb kFeedbackSuccessBg{232, 244, 238};
    static constexpr UiRgb kFeedbackError{0xB8, 0x36, 0x2C};       // #B8362C
    static constexpr UiRgb kFeedbackErrorBg{253, 236, 234};
    static constexpr UiRgb kFeedbackErrorBorder{236, 192, 188};
};

struct UiSegmentVisual {
    UiRgb background = UiPalette::kGroupBg;
    UiRgb text = UiPalette::kToolbarIconNeutral;
    UiRgb border = UiPalette::kControlBorder;
    bool drawSurface = false;
    bool drawBorder = false;
};

// Disable input without hiding the currently selected segment. Focus remains
// the native owner's separate cue; it must not change the selected state.
constexpr UiSegmentVisual ResolveSegmentVisual(bool enabled, bool selected,
                                               bool hovered, bool pressed) noexcept {
    UiSegmentVisual visual{};
    if (!enabled) {
        visual.text = UiPalette::kTextDisabled;
        if (selected) {
            visual.background = UiPalette::kSurfaceCard;
            visual.border = UiPalette::kControlBorder;
            visual.drawSurface = true;
            visual.drawBorder = true;
        }
    } else if (selected) {
        visual.background = pressed ? UiPalette::kToolbarPressFill :
            (hovered ? UiPalette::kToolbarHoverFill : UiPalette::kToolbarSelectedFill);
        visual.text = UiPalette::kBrandLightText;
        visual.border = UiPalette::kToolbarSelectedBorder;
        visual.drawSurface = true;
        visual.drawBorder = true;
    } else if (pressed || hovered) {
        visual.background = pressed ? UiPalette::kToolbarPressFill : UiPalette::kToolbarHoverFill;
        visual.text = UiPalette::kBrandLightText;
        visual.drawSurface = true;
    }
    return visual;
}

// UI font roles are logical DIP; document/image text has separate ownership.
struct UiTypography {
    static constexpr const wchar_t* family = L"Microsoft YaHei UI";
    static constexpr int title = 16;
    static constexpr int section = 15;
    static constexpr int body = 14;
    static constexpr int compact = 13;
    static constexpr int auxiliary = 12;
    static constexpr int numeric = body;
};

// Native Tooltip controls retain the Windows theme and accessibility colors.
// Share their DIP metrics and dwell timing across the Viewer and Settings.
struct UiTooltipStyle {
    static constexpr int viewerMaximumWidth = 360;
    static constexpr int settingsMaximumWidth = 420;
    static constexpr int horizontalMargin = 6;
    static constexpr int verticalMargin = 4;
    static constexpr unsigned hoverDelayMs = 500u;
};

struct UiTooltipRect { int left, top, right, bottom; };
struct UiTooltipPlacement {
    int x = 0;
    int y = 0;
    bool valid = false;
    bool avoidsAnchor = false;
};

// Device pixels, with an already measured native bubble and monitor/client
// bounds. Clamp the orthogonal axis first, then try the opposite side; only
// overlap the anchor when every side is too small. Negative monitor origins
// are ordinary coordinates, not an error condition.
constexpr UiTooltipPlacement PlaceUiTooltip(UiTooltipRect anchor, UiTooltipRect bounds,
    int width, int height, int gap, bool preferRight) noexcept {
    if (width <= 0 || height <= 0 || gap < 0 || anchor.right <= anchor.left ||
        anchor.bottom <= anchor.top || bounds.right - bounds.left < width ||
        bounds.bottom - bounds.top < height) return {};
    const int maxX = bounds.right - width, maxY = bounds.bottom - height;
    const int centerX = anchor.left + (anchor.right - anchor.left - width) / 2;
    const int centerY = anchor.top + (anchor.bottom - anchor.top - height) / 2;
    const int x = std::clamp(centerX, bounds.left, maxX);
    const int y = std::clamp(centerY, bounds.top, maxY);
    const UiTooltipPlacement right{anchor.right + gap, y, true, true};
    const UiTooltipPlacement above{x, anchor.top - gap - height, true, true};
    const UiTooltipPlacement below{x, anchor.bottom + gap, true, true};
    const UiTooltipPlacement left{anchor.left - gap - width, y, true, true};
    const UiTooltipPlacement candidates[] = {preferRight ? right : above,
        preferRight ? above : below, preferRight ? below : right, left};
    for (const auto& candidate : candidates) {
        if (candidate.x >= bounds.left && candidate.x <= maxX &&
            candidate.y >= bounds.top && candidate.y <= maxY) return candidate;
    }
    // Last resort: minimize the covered portion of the anchor within bounds.
    UiTooltipPlacement best{};
    long long bestOverlap = -1;
    for (const auto& candidate : candidates) {
        const int px = std::clamp(candidate.x, bounds.left, maxX);
        const int py = std::clamp(candidate.y, bounds.top, maxY);
        const int overlapX = std::max(0, std::min(px + width, anchor.right) - std::max(px, anchor.left));
        const int overlapY = std::max(0, std::min(py + height, anchor.bottom) - std::max(py, anchor.top));
        const long long overlap = static_cast<long long>(overlapX) * overlapY;
        if (bestOverlap < 0 || overlap < bestOverlap) {
            bestOverlap = overlap;
            best = {px, py, true, overlap == 0};
        }
    }
    return best;
}

enum class UiToastKind {
    ActionSuccess,
    Status,
    Undoable,
    WarningOrError,
};

// Shared, stateless presentation for Viewer overlays and Shell failure toasts.
struct UiToastStyle {
    static constexpr unsigned actionSuccessDurationMs = 1200u;
    static constexpr unsigned statusDurationMs = 1000u;
    static constexpr unsigned undoableDurationMs = 2000u;
    static constexpr unsigned warningDurationMs = 3000u;
    // Preserve the established independent Shell notification lifetime.
    static constexpr unsigned shellSelectionErrorDurationMs = statusDurationMs;
    static constexpr unsigned fadeInDurationMs = 80u;
    static constexpr unsigned fadeOutDurationMs = 80u;
    static constexpr float maximumWidth = 460.0f;
    static constexpr float minimumWidth = 88.0f;
    static constexpr float minimumHeight = 34.0f;
    static constexpr float horizontalPadding = 10.0f;
    static constexpr float glyphExtent = 16.0f;
    static constexpr float glyphGap = 7.0f;
    static constexpr float verticalPadding = 6.0f;
    static constexpr float bottomMargin = 18.0f;
    static constexpr float radius = 7.0f;
    // Light-card presentation; timing and notification ownership are unchanged.
    static constexpr float backgroundGray = 1.0f;
    static constexpr float backgroundAlpha = 0.98f;
    static constexpr float textAlpha = 0.98f;
    static constexpr UiRgb textColor = UiPalette::kNeutralText;
    static constexpr UiRgb borderColor = UiPalette::kDivider;
    static constexpr float borderWidth = 1.0f;
    static constexpr UiRgb Accent(UiToastKind kind) noexcept {
        switch (kind) {
            case UiToastKind::ActionSuccess: return UiPalette::kFeedbackSuccess;
            case UiToastKind::Undoable: return UiPalette::kPrimarySubmit;
            case UiToastKind::WarningOrError: return UiPalette::kFeedbackError;
            case UiToastKind::Status: return UiPalette::kNeutralSecondary;
        }
        return UiPalette::kNeutralSecondary;
    }
    static constexpr float fontSize = UiTypography::compact;
    static constexpr const wchar_t* fontFamily = UiTypography::family;
};

constexpr unsigned ToastDurationMs(UiToastKind kind) noexcept {
    switch (kind) {
        case UiToastKind::ActionSuccess: return UiToastStyle::actionSuccessDurationMs;
        case UiToastKind::Status: return UiToastStyle::statusDurationMs;
        case UiToastKind::Undoable: return UiToastStyle::undoableDurationMs;
        case UiToastKind::WarningOrError: return UiToastStyle::warningDurationMs;
    }
    return UiToastStyle::statusDurationMs;
}

struct UiToastFrame {
    float opacity = 1.0f;
    float slideDip = 0.0f;
};

inline UiToastFrame ToastFrame(unsigned long long elapsed, unsigned duration,
    bool animations) noexcept {
    if (elapsed >= duration) return {0.0f, 0.0f};
    if (!animations) return {};
    constexpr float fadeInMs = static_cast<float>(UiToastStyle::fadeInDurationMs);
    constexpr float fadeOutMs = static_cast<float>(UiToastStyle::fadeOutDurationMs);
    const float progress = std::clamp(static_cast<float>(elapsed) / fadeInMs, 0.0f, 1.0f);
    const float inverse = 1.0f - progress;
    const float ease = 1.0f - inverse * inverse * inverse;
    float opacity = ease;
    if (duration > UiToastStyle::fadeOutDurationMs &&
        elapsed > duration - UiToastStyle::fadeOutDurationMs) {
        opacity *= std::clamp(static_cast<float>(duration - elapsed) / fadeOutMs, 0.0f, 1.0f);
    }
    return {opacity, 4.0f * (1.0f - ease)};
}

enum class UiPanelChromeVariant {
    Toolbar,
    Workspace,
};

struct UiPanelChromeStyle {
    float backgroundGray = UiPalette::kSurfacePanel.Rf();
    float backgroundAlpha = 1.0f;
    float borderGray = 0.78f;
    float borderAlpha = 0.72f;
    float radiusDip = 18.0f;
    float borderWidthDip = 1.0f;
    bool drawBorder = false;
};

constexpr UiPanelChromeStyle PanelChromeStyle(UiPanelChromeVariant variant) noexcept {
    if (variant == UiPanelChromeVariant::Workspace) {
        return UiPanelChromeStyle{UiPalette::kSurfacePanel.Rf(), 1.0f, 0.85f, 0.72f, 18.0f, 1.0f, true};
    }
    return UiPanelChromeStyle{UiPalette::kSurfacePanel.Rf(), 1.0f, 0.85f, 0.72f, 18.0f, 1.0f, true};
}

} // namespace fasticc
