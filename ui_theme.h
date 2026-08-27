#pragma once

namespace fasticc {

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
