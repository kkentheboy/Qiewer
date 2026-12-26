#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

namespace fasticc {

struct HslColor {
    double h = 0.0; // [0, 360)
    double s = 0.0; // [0, 1]
    double l = 0.0; // [0, 1]
};

HslColor RgbToHsl(std::uint32_t rgb) noexcept;
std::uint32_t HslToRgb(double h, double s, double l) noexcept;
bool ParseHexRgb(const std::wstring& text, std::uint32_t* outRgb) noexcept;
std::wstring FormatHexRgb(std::uint32_t rgb);

// Modal, self-drawn HSL colour picker matching Qiewer's light Inspector theme.
// Presentation-only helper: never owns DocumentSession or persistent state.
// `onPreview` (optional) is invoked on interactive changes so the caller can
// project a transient preview without mutating document state; explicit cancel
// (Cancel button / Esc / toggling the trigger button) returns false without
// modifying `*outRgb`, while clicking outside after changing the color commits
// the previewed value and returns true.
bool ShowHslColorPicker(
    HWND owner,
    HINSTANCE instance,
    POINT anchorBelow,
    std::uint32_t initialRgb,
    std::uint32_t* outRgb,
    const std::function<void(std::uint32_t)>& onPreview = {},
    HWND triggerButton = nullptr);

} // namespace fasticc
