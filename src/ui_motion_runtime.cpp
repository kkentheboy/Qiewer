#include "ui_motion_runtime.h"

#include <algorithm>

namespace fasticc {

UINT UiMotionRuntime::TickIntervalUs(HWND hwnd) {
    HMONITOR monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    if (cachedIntervalUs_ != 0u && monitor == cachedMonitor_) return cachedIntervalUs_;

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
    // Exact microsecond frame period aligned to monitor VSync (60Hz -> 16667us,
    // 120Hz -> 8333us, 144Hz -> 6944us, 240Hz -> 4167us) to avoid ms-quantization beat drift.
    cachedIntervalUs_ = std::clamp<UINT>((1000000u + hz / 2u) / hz, 2777u, 16667u);
    cachedIntervalMs_ = std::clamp<UINT>((1000u + hz / 2u) / hz, 4u, 16u);
    return cachedIntervalUs_;
}

UINT UiMotionRuntime::TickIntervalMs(HWND hwnd) {
    (void)TickIntervalUs(hwnd);
    return cachedIntervalMs_;
}

void UiMotionRuntime::InvalidateDisplayTiming() noexcept {
    cachedMonitor_ = nullptr;
    cachedIntervalMs_ = 0u;
    cachedIntervalUs_ = 0u;
}

std::uint64_t UiMotionRuntime::MonotonicMicrosecondsNow() noexcept {
    static const std::uint64_t frequency = []() noexcept -> std::uint64_t {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) && value.QuadPart > 0
            ? static_cast<std::uint64_t>(value.QuadPart)
            : 0u;
    }();
    if (frequency != 0u) {
        LARGE_INTEGER counter{};
        if (QueryPerformanceCounter(&counter) && counter.QuadPart > 0) {
            const std::uint64_t ticks = static_cast<std::uint64_t>(counter.QuadPart);
            const std::uint64_t seconds = ticks / frequency;
            const std::uint64_t remainder = ticks % frequency;
            const std::uint64_t micros =
                seconds * 1000000ull + (remainder * 1000000ull) / frequency;
            return micros == 0u ? 1u : micros;
        }
    }
    const std::uint64_t fallback = static_cast<std::uint64_t>(GetTickCount64()) * 1000ull;
    return fallback == 0u ? 1u : fallback;
}

std::uint64_t UiMotionRuntime::MonotonicMillisecondsNow() noexcept {
    const std::uint64_t ms = MonotonicMicrosecondsNow() / 1000ull;
    return ms == 0u ? 1u : ms;
}

double UiMotionRuntime::MonotonicMillisecondsPreciseNow() noexcept {
    return static_cast<double>(MonotonicMicrosecondsNow()) / 1000.0;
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
    if (nowMs == 0u) nowMs = MonotonicMillisecondsNow();
    const std::uint64_t elapsed = nowMs >= startedAtMs ? nowMs - startedAtMs : 0u;
    return EaseOutCubic(static_cast<float>(elapsed) / static_cast<float>(durationMs));
}

float UiMotionRuntime::ProgressUs(
    std::uint64_t startedAtUs,
    UINT durationMs,
    std::uint64_t nowUs) noexcept {
    if (startedAtUs == 0u || durationMs == 0u) return 1.0f;
    if (nowUs == 0u) nowUs = MonotonicMicrosecondsNow();
    const std::uint64_t elapsedUs = nowUs >= startedAtUs ? nowUs - startedAtUs : 0u;
    const double durationUs = static_cast<double>(durationMs) * 1000.0;
    return EaseOutCubic(static_cast<float>(static_cast<double>(elapsedUs) / durationUs));
}

float UiMotionRuntime::ProgressPrecise(
    double startedAtMs,
    UINT durationMs,
    double nowMs) noexcept {
    if (startedAtMs <= 0.0 || durationMs == 0u) return 1.0f;
    if (nowMs <= 0.0) nowMs = MonotonicMillisecondsPreciseNow();
    const double elapsedMs = nowMs >= startedAtMs ? nowMs - startedAtMs : 0.0;
    return EaseOutCubic(static_cast<float>(elapsedMs / static_cast<double>(durationMs)));
}

}  // namespace fasticc
