#include "performance_metrics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fasticc {
namespace {

constexpr std::size_t kMaximumSamplesPerStage = 4096u;

const wchar_t* StageName(PerformanceStage stage) noexcept {
    switch (stage) {
        case PerformanceStage::StartupWindowCreated: return L"startup_window_created";
        case PerformanceStage::StartupFirstPaint: return L"startup_first_paint";
        case PerformanceStage::StartupInitialImage: return L"startup_initial_image";
        case PerformanceStage::CacheQuery: return L"cache_query";
        case PerformanceStage::DiskRead: return L"disk_read";
        case PerformanceStage::JpegDecode: return L"jpeg_decode";
        case PerformanceStage::Orientation: return L"orientation";
        case PerformanceStage::Resize: return L"resize";
        case PerformanceStage::Icc: return L"icc";
        case PerformanceStage::MonitorIcc: return L"monitor_icc";
        case PerformanceStage::IccCpu: return L"icc_thread_cpu";
        case PerformanceStage::D2dUpload: return L"d2d_upload";
        case PerformanceStage::FirstDraw: return L"first_draw";
        case PerformanceStage::ZoomFrameInterval: return L"zoom_frame_interval";
        case PerformanceStage::UiPaint: return L"ui_paint";
        case PerformanceStage::GestureTrailPaint: return L"gesture_trail_paint";
        case PerformanceStage::NavigationVisualAck: return L"navigation_visual_ack";
        case PerformanceStage::NavigationFirstTarget: return L"navigation_first_target";
        case PerformanceStage::NavigationViewportReady: return L"navigation_viewport_ready";
        case PerformanceStage::NavigationDisplayLatency: return L"navigation_display_latency";
        case PerformanceStage::CompareNavigationDisplayLatency: return L"compare_navigation_display_latency";
        case PerformanceStage::RawPreviewDecode: return L"raw_preview_decode";
        case PerformanceStage::RawFullDecode: return L"raw_full_decode";
        case PerformanceStage::PsdPreviewDecode: return L"psd_preview_decode";
        case PerformanceStage::AiPreviewDecode: return L"ai_preview_decode";
        case PerformanceStage::RegionDecode: return L"region_decode";
        case PerformanceStage::IpcRoundTrip: return L"ipc_round_trip";
        case PerformanceStage::LargeRasterFirstVisible: return L"large_raster_first_visible";
        case PerformanceStage::LargeRasterViewportReady: return L"large_raster_viewport_ready";
        case PerformanceStage::LargeRasterFullUpgrade: return L"large_raster_full_upgrade";
        case PerformanceStage::Count: break;
    }
    return L"unknown";
}

double QpcFrequency() noexcept {
#ifdef _WIN32
    static const double frequency = []() noexcept {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) && value.QuadPart > 0
            ? static_cast<double>(value.QuadPart)
            : 1.0;
    }();
    return frequency;
#else
    return 1.0;
#endif
}

}  // namespace

std::int64_t QueryPerformanceTicks() noexcept {
#ifdef _WIN32
    LARGE_INTEGER value{};
    return QueryPerformanceCounter(&value) ? value.QuadPart : 0;
#else
    return 0;
#endif
}

PerformanceMetrics& PerformanceMetrics::Global() noexcept {
    static PerformanceMetrics metrics;
    return metrics;
}

void PerformanceMetrics::RecordTicks(PerformanceStage stage, std::int64_t ticks) noexcept {
    if (ticks < 0 || stage >= PerformanceStage::Count) return;
    RecordMilliseconds(stage, static_cast<double>(ticks) * 1000.0 / QpcFrequency());
}

void PerformanceMetrics::RecordMilliseconds(PerformanceStage stage, double milliseconds) noexcept {
    if (stage >= PerformanceStage::Count || !std::isfinite(milliseconds) || milliseconds < 0.0) return;
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        StageStats& stats = stages_[static_cast<std::size_t>(stage)];
        ++stats.count;
        stats.totalMilliseconds += milliseconds;
        if (stats.count == 1u) {
            stats.minimumMilliseconds = milliseconds;
            stats.maximumMilliseconds = milliseconds;
        } else {
            stats.minimumMilliseconds = std::min(stats.minimumMilliseconds, milliseconds);
            stats.maximumMilliseconds = std::max(stats.maximumMilliseconds, milliseconds);
        }
        if (stats.samples.size() < kMaximumSamplesPerStage) {
            stats.samples.push_back(milliseconds);
        } else {
            stats.samples[static_cast<std::size_t>(stats.count % kMaximumSamplesPerStage)] = milliseconds;
        }
    } catch (...) {
        // Telemetry must never affect image loading or rendering.
    }
}

std::wstring PerformanceMetrics::FormatSummary() const {
    std::wstringstream output;
    output << std::fixed << std::setprecision(2);
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::size_t index = 0; index < static_cast<std::size_t>(PerformanceStage::Count); ++index) {
        const StageStats& stats = stages_[index];
        if (stats.count == 0u) continue;
        std::vector<double> sorted = stats.samples;
        std::sort(sorted.begin(), sorted.end());
        const auto percentileIndex = [&](std::size_t percentile) {
            if (sorted.empty()) return std::size_t{0};
            return std::min(sorted.size() - 1u,
                (sorted.size() * percentile + 99u) / 100u - 1u);
        };
        const std::size_t p50Index = percentileIndex(50u);
        const std::size_t p95Index = percentileIndex(95u);
        const std::size_t p99Index = percentileIndex(99u);
        const double average = stats.totalMilliseconds / static_cast<double>(stats.count);
        output << StageName(static_cast<PerformanceStage>(index))
            << "{n=" << stats.count
            << ",avg=" << average
            << ",total=" << stats.totalMilliseconds
            << ",p50=" << (sorted.empty() ? 0.0 : sorted[p50Index])
            << ",p95=" << (sorted.empty() ? 0.0 : sorted[p95Index])
            << ",p99=" << (sorted.empty() ? 0.0 : sorted[p99Index])
            << ",min=" << stats.minimumMilliseconds
            << ",max=" << stats.maximumMilliseconds << "};";
    }
    return output.str();
}

ScopedPerformanceStage::ScopedPerformanceStage(PerformanceStage stage) noexcept
    : stage_(stage), started_(QueryPerformanceTicks()) {}

ScopedPerformanceStage::~ScopedPerformanceStage() noexcept {
    const std::int64_t finished = QueryPerformanceTicks();
    if (started_ != 0 && finished >= started_) {
        PerformanceMetrics::Global().RecordTicks(stage_, finished - started_);
    }
}

}  // namespace fasticc
