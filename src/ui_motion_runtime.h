#pragma once

#include <windows.h>

#include <cstdint>

namespace fasticc {

// Shared frame-pacing primitive for UI motion. It intentionally owns timing
// policy only; each workspace keeps semantic state/geometry ownership.
class UiMotionRuntime {
public:
    UINT TickIntervalMs(HWND hwnd);
    UINT TickIntervalUs(HWND hwnd);
    void InvalidateDisplayTiming() noexcept;

    static std::uint64_t MonotonicMicrosecondsNow() noexcept;
    static std::uint64_t MonotonicMillisecondsNow() noexcept;
    static double MonotonicMillisecondsPreciseNow() noexcept;

    static float EaseOutCubic(float t) noexcept;
    static float Progress(
        std::uint64_t startedAtMs,
        UINT durationMs,
        std::uint64_t nowMs = 0u) noexcept;
    static float ProgressUs(
        std::uint64_t startedAtUs,
        UINT durationMs,
        std::uint64_t nowUs = 0u) noexcept;
    static float ProgressPrecise(
        double startedAtMs,
        UINT durationMs,
        double nowMs = 0.0) noexcept;

private:
    HMONITOR cachedMonitor_ = nullptr;
    UINT cachedIntervalMs_ = 0u;
    UINT cachedIntervalUs_ = 0u;
};

}  // namespace fasticc
