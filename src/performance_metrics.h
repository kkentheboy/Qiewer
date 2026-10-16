#pragma once

#include <cstdint>
#include <cstddef>
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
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
    UiBrushAcquire,
    UiToast,
    UiImageInfo,
    UiLucide,
    GestureTrailPaint,
    NavigationVisualAck,
    NavigationFirstTarget,
    NavigationViewportReady,
    NavigationDisplayLatency,
    CompareNavigationDisplayLatency,
    RawPreviewDecode,
    RawEmbeddedStructured,
    RawEmbeddedHeadScan,
    RawEmbeddedTailScan,
    RawEmbeddedFullScan,
    RawEmbeddedCandidate,
    RawEmbeddedCopy,
    RawFullDecode,
    PsdPreviewDecode,
    AiPreviewDecode,
    PsdEditEntry,
    AiEditEntry,
    PsdOpen,
    PsdLayerIndex,
    PsdTextInput,
    PsdFontCheck,
    PsdTextOverflow,
    PsdSnapshot,
    PsdExactPreview,
    PsdSaveCopyApply,
    PsdSaveTotal,
    PsdSaveSerialize,
    PsdSaveWrite,
    PsdSaveVerify,
    PsdSavePublish,
    AiOpen,
    AiElementIndex,
    AiRender,
    AiResultPost,
    AiResultReceive,
    AiHitGrid,
    AiTree,
    AiPaintBase,
    AiPaintDetail,
    AiPaintOverlay,
    AiPaint,
    AiBitBlt,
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

    // Optional diagnostic transport, never request or session authority.
    using EventSink = void (*)(const wchar_t*, const std::wstring&) noexcept;
    void SetEventSink(EventSink sink) noexcept;
    bool EventSinkEnabled() const noexcept;
    void EmitEvent(PerformanceStage stage, const std::wstring& context,
        const wchar_t* event, double milliseconds = 0.0) const noexcept;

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
    std::atomic<EventSink> eventSink_{nullptr};
};

class ScopedPerformanceStage {
public:
    explicit ScopedPerformanceStage(PerformanceStage stage) noexcept;
    ScopedPerformanceStage(PerformanceStage stage, std::wstring_view context) noexcept;
    ~ScopedPerformanceStage() noexcept;

    ScopedPerformanceStage(const ScopedPerformanceStage&) = delete;
    ScopedPerformanceStage& operator=(const ScopedPerformanceStage&) = delete;

private:
    PerformanceStage stage_;
    std::int64_t started_ = 0;
    std::wstring context_;
};

}  // namespace fasticc
