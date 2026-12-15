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

// Shared dual-accent palette (amber for brand & primary submit; low-saturation
// blue for tool/mode/toggle selection). Platform-independent so layout/contract
// tests can consume it without pulling in Windows/D2D headers.
struct UiPalette {
    // Brand & Primary Submit (Amber)
    static constexpr UiRgb kBrandAccent{0xB5, 0x73, 0x35};         // #B57335
    static constexpr UiRgb kPrimarySubmit{0x96, 0x5B, 0x28};       // #965B28
    static constexpr UiRgb kPrimarySubmitHover{0x9E, 0x62, 0x2B};  // #9E622B
    static constexpr UiRgb kPrimarySubmitPress{0x83, 0x4C, 0x21};  // #834C21
    static constexpr UiRgb kPrimarySubmitDisabled{0xDF, 0xCC, 0xB8};

    // Tool / Mode / Toggle Accent (Low-saturation Blue)
    static constexpr UiRgb kToolAccent{0x48, 0x6C, 0x95};          // #486C95
    static constexpr UiRgb kToolSelectedFill{0xED, 0xF3, 0xFA};    // #EDF3FA
    static constexpr UiRgb kToolSelectedHover{0xE1, 0xEB, 0xF6};   // #E1EBF6
    static constexpr UiRgb kToolSelectedPress{0xD5, 0xE3, 0xF2};   // #D5E3F2
    static constexpr UiRgb kToolSelectedBorder{0xCA, 0xDB, 0xEC};  // #CADBEC
    static constexpr UiRgb kToolSelectedText{0x36, 0x5D, 0x86};    // #365D86

    // Brand Light Selection (History current item, etc.)
    static constexpr UiRgb kBrandLightFill{0xFB, 0xF4, 0xEC};      // #FBF4EC
    static constexpr UiRgb kBrandLightBorder{0xE7, 0xCE, 0xB2};    // #E7CEB2
    static constexpr UiRgb kBrandLightText{0x8F, 0x54, 0x20};      // #8F5420

    // Surfaces & Text
    static constexpr UiRgb kSurfacePanel{0xF6, 0xF6, 0xF6};        // #F6F6F6
    static constexpr UiRgb kSurfaceCard{0xFF, 0xFF, 0xFF};         // #FFFFFF
    static constexpr UiRgb kTextPrimary{0x33, 0x41, 0x55};         // #334155
    static constexpr UiRgb kTextSecondary{0x47, 0x55, 0x69};       // #475569
    static constexpr UiRgb kTextMuted{0x64, 0x74, 0x8B};           // #64748B
    static constexpr UiRgb kTextDisabled{0x9A, 0xA3, 0xB8};        // #9AA3B8
    static constexpr UiRgb kControlBorder{0xCB, 0xD5, 0xE1};       // #CBD5E1

    // Neutrals & Dividers
    static constexpr UiRgb kGroupBg{0xE8, 0xEA, 0xED};             // #E8EAED
    static constexpr UiRgb kQuietControlFill{0xF1, 0xF3, 0xF5};    // #F1F3F5
    static constexpr UiRgb kQuietControlHover{0xE9, 0xED, 0xF1};   // #E9EDF1
    static constexpr UiRgb kQuietControlPress{0xDF, 0xE5, 0xEB};   // #DFE5EB
    static constexpr UiRgb kDivider{0xDE, 0xE2, 0xE6};             // #DEE2E6
    static constexpr UiRgb kShellBorder{0xCD, 0xCD, 0xCD};         // #CDCDCD
    static constexpr UiRgb kProgressTrack{0xDC, 0xE2, 0xE8};       // #DCE2E8
    static constexpr UiRgb kTableHeaderBg{0xF8, 0xFA, 0xFC};       // #F8FAFC

    // Feedback
    static constexpr UiRgb kFeedbackSuccess{0x29, 0x6E, 0x4D};     // #296E4D
    static constexpr UiRgb kFeedbackError{0xB8, 0x36, 0x2C};       // #B8362C
};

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
    static constexpr unsigned durationMs = statusDurationMs;
    static constexpr unsigned fadeInDurationMs = 80u;
    static constexpr unsigned fadeOutDurationMs = 80u;
    static constexpr float maximumWidth = 460.0f;
    static constexpr float minimumWidth = 88.0f;
    static constexpr float minimumHeight = 34.0f;
    static constexpr float horizontalPadding = 10.0f;
    static constexpr float verticalPadding = 6.0f;
    static constexpr float bottomMargin = 18.0f;
    static constexpr float radius = 7.0f;
    static constexpr float backgroundGray = 0.10f;
    static constexpr float backgroundAlpha = 0.82f;
    static constexpr float textAlpha = 0.98f;
    static constexpr float fontSize = 13.0f;
    static constexpr const wchar_t* fontFamily = L"Microsoft YaHei UI";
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
    float backgroundGray = 0.965f;
    float backgroundAlpha = 1.0f;
    float borderGray = 0.78f;
    float borderAlpha = 0.72f;
    float radiusDip = 18.0f;
    float borderWidthDip = 1.0f;
    bool drawBorder = false;
};

constexpr UiPanelChromeStyle PanelChromeStyle(UiPanelChromeVariant variant) noexcept {
    if (variant == UiPanelChromeVariant::Workspace) {
        return UiPanelChromeStyle{0.965f, 0.98f, 0.78f, 0.72f, 18.0f, 1.0f, true};
    }
    return UiPanelChromeStyle{0.965f, 1.0f, 0.78f, 0.0f, 18.0f, 0.0f, false};
}

} // namespace fasticc
