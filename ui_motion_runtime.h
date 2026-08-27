#pragma once

#include <windows.h>

#include <cstdint>

namespace fasticc {

// Shared frame-pacing primitive for UI motion. It intentionally owns timing
// policy only; each workspace keeps semantic state/geometry ownership.
class UiMotionRuntime {
public:
    UINT TickIntervalMs(HWND hwnd);
    void InvalidateDisplayTiming() noexcept;

    static float EaseOutCubic(float t) noexcept;
    static float Progress(
        std::uint64_t startedAtMs,
        UINT durationMs,
        std::uint64_t nowMs = 0u) noexcept;

private:
    HMONITOR cachedMonitor_ = nullptr;
    UINT cachedIntervalMs_ = 0u;
};

}  // namespace fasticc
