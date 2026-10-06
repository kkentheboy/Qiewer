#pragma once

#include <cstdint>
#include <cstddef>
#include <array>
#include <mutex>
#include <string>
#include <vector>

namespace fasticc {

enum class PerformanceStage : std::uint8_t {
    StartupWindowCreated,
    StartupFirstPaint,
    StartupInitialImage,
    CacheQuery,
    DiskRead,
    JpegDecode,
    Orientation,
    Resize,
    Icc,
    MonitorIcc,
    IccCpu,
    D2dUpload,
    FirstDraw,
    ZoomFrameInterval,
    UiPaint,
    GestureTrailPaint,
    NavigationVisualAck,
    NavigationFirstTarget,
    NavigationViewportReady,
    NavigationDisplayLatency,
    CompareNavigationDisplayLatency,
    RawPreviewDecode,
    RawFullDecode,
    PsdPreviewDecode,
    AiPreviewDecode,
    RegionDecode,
    IpcRoundTrip,
    LargeRasterFirstVisible,
    LargeRasterViewportReady,
    LargeRasterFullUpgrade,
    Count
};

std::int64_t QueryPerformanceTicks() noexcept;

class PerformanceMetrics {
public:
    static PerformanceMetrics& Global() noexcept;

    void RecordTicks(PerformanceStage stage, std::int64_t ticks) noexcept;
    void RecordMilliseconds(PerformanceStage stage, double milliseconds) noexcept;
    std::wstring FormatSummary() const;

private:
    PerformanceMetrics() = default;
    PerformanceMetrics(const PerformanceMetrics&) = delete;
    PerformanceMetrics& operator=(const PerformanceMetrics&) = delete;

    struct StageStats {
        std::uint64_t count = 0;
        double totalMilliseconds = 0.0;
        double minimumMilliseconds = 0.0;
        double maximumMilliseconds = 0.0;
        std::vector<double> samples;
    };

    mutable std::mutex mutex_;
    std::array<StageStats, static_cast<std::size_t>(PerformanceStage::Count)> stages_{};
};

class ScopedPerformanceStage {
public:
    explicit ScopedPerformanceStage(PerformanceStage stage) noexcept;
    ~ScopedPerformanceStage() noexcept;

    ScopedPerformanceStage(const ScopedPerformanceStage&) = delete;
    ScopedPerformanceStage& operator=(const ScopedPerformanceStage&) = delete;

private:
    PerformanceStage stage_;
    std::int64_t started_ = 0;
};

}  // namespace fasticc
