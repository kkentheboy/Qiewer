#pragma once

#include <algorithm>

namespace fasticc {

// Shared, stateless presentation for Viewer overlays and Shell failure toasts.
struct UiToastStyle {
    static constexpr unsigned durationMs = 1600u;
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

struct UiToastFrame {
    float opacity = 1.0f;
    float slideDip = 0.0f;
};

inline UiToastFrame ToastFrame(unsigned long long elapsed, unsigned duration,
    bool animations) noexcept {
    if (elapsed >= duration) return {0.0f, 0.0f};
    if (!animations) return {};
    const float progress = std::clamp(static_cast<float>(elapsed) / 120.0f, 0.0f, 1.0f);
    const float inverse = 1.0f - progress;
    const float ease = 1.0f - inverse * inverse * inverse;
    float opacity = ease;
    if (duration > 180u && elapsed > duration - 180u) {
        opacity *= std::clamp(static_cast<float>(duration - elapsed) / 180.0f, 0.0f, 1.0f);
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
