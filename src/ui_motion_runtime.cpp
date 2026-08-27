#include "ui_motion_runtime.h"

#include <algorithm>

namespace fasticc {

UINT UiMotionRuntime::TickIntervalMs(HWND hwnd) {
    HMONITOR monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    if (cachedIntervalMs_ != 0u && monitor == cachedMonitor_) return cachedIntervalMs_;

    UINT hz = 60u;
    if (monitor) {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info)) {
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsExW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode, 0) &&
                mode.dmDisplayFrequency >= 30u && mode.dmDisplayFrequency <= 360u) {
                hz = mode.dmDisplayFrequency;
            }
        }
    } else if (hwnd) {
        HDC dc = GetDC(hwnd);
        if (dc) {
            const int queried = GetDeviceCaps(dc, VREFRESH);
            ReleaseDC(hwnd, dc);
            if (queried >= 30 && queried <= 360) hz = static_cast<UINT>(queried);
        }
    }

    cachedMonitor_ = monitor;
    // 60Hz -> 16ms, 120Hz -> 8ms, 144Hz -> 7ms. Progress remains time-based.
    cachedIntervalMs_ = std::clamp<UINT>((1000u + hz / 2u) / hz, 4u, 16u);
    return cachedIntervalMs_;
}

void UiMotionRuntime::InvalidateDisplayTiming() noexcept {
    cachedMonitor_ = nullptr;
    cachedIntervalMs_ = 0u;
}

float UiMotionRuntime::EaseOutCubic(float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

float UiMotionRuntime::Progress(
    std::uint64_t startedAtMs,
    UINT durationMs,
    std::uint64_t nowMs) noexcept {
    if (startedAtMs == 0u || durationMs == 0u) return 1.0f;
    if (nowMs == 0u) nowMs = GetTickCount64();
    const std::uint64_t elapsed = nowMs >= startedAtMs ? nowMs - startedAtMs : 0u;
    return EaseOutCubic(static_cast<float>(elapsed) / static_cast<float>(durationMs));
}

}  // namespace fasticc
