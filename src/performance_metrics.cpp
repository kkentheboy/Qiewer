#include "performance_metrics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <vector>
#include <utility>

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
        case PerformanceStage::UiBrushAcquire: return L"ui_brush_acquire";
        case PerformanceStage::UiToast: return L"ui_toast";
        case PerformanceStage::UiImageInfo: return L"ui_image_info";
        case PerformanceStage::UiLucide: return L"ui_lucide";
        case PerformanceStage::GestureTrailPaint: return L"gesture_trail_paint";
        case PerformanceStage::NavigationVisualAck: return L"navigation_visual_ack";
        case PerformanceStage::NavigationFirstTarget: return L"navigation_first_target";
        case PerformanceStage::NavigationViewportReady: return L"navigation_viewport_ready";
        case PerformanceStage::NavigationDisplayLatency: return L"navigation_display_latency";
        case PerformanceStage::CompareNavigationDisplayLatency: return L"compare_navigation_display_latency";
        case PerformanceStage::RawPreviewDecode: return L"raw_preview_decode";
        case PerformanceStage::RawEmbeddedStructured: return L"raw_embedded_structured";
        case PerformanceStage::RawEmbeddedHeadScan: return L"raw_embedded_head_scan";
        case PerformanceStage::RawEmbeddedTailScan: return L"raw_embedded_tail_scan";
        case PerformanceStage::RawEmbeddedFullScan: return L"raw_embedded_full_scan";
        case PerformanceStage::RawEmbeddedCandidate: return L"raw_embedded_candidate";
        case PerformanceStage::RawEmbeddedCopy: return L"raw_embedded_copy";
        case PerformanceStage::RawFullDecode: return L"raw_full_decode";
        case PerformanceStage::PsdPreviewDecode: return L"psd_preview_decode";
        case PerformanceStage::AiPreviewDecode: return L"ai_preview_decode";
        case PerformanceStage::PsdEditEntry: return L"psd_edit_entry";
        case PerformanceStage::AiEditEntry: return L"ai_edit_entry";
        case PerformanceStage::PsdOpen: return L"psd_open";
        case PerformanceStage::PsdLayerIndex: return L"psd_layer_index";
        case PerformanceStage::PsdTextInput: return L"psd_text_input";
        case PerformanceStage::PsdFontCheck: return L"psd_font_check";
        case PerformanceStage::PsdTextOverflow: return L"psd_text_overflow";
        case PerformanceStage::PsdSnapshot: return L"psd_snapshot";
        case PerformanceStage::PsdExactPreview: return L"psd_exact_preview";
        case PerformanceStage::PsdSaveCopyApply: return L"psd_save_copy_apply";
        case PerformanceStage::PsdSaveTotal: return L"psd_save_total";
        case PerformanceStage::PsdSaveSerialize: return L"psd_save_serialize";
        case PerformanceStage::PsdSaveWrite: return L"psd_save_write";
        case PerformanceStage::PsdSaveVerify: return L"psd_save_verify";
        case PerformanceStage::PsdSavePublish: return L"psd_save_publish";
        case PerformanceStage::AiOpen: return L"ai_open";
        case PerformanceStage::AiElementIndex: return L"ai_element_index";
        case PerformanceStage::AiRender: return L"ai_render";
        case PerformanceStage::AiResultPost: return L"ai_result_post";
        case PerformanceStage::AiResultReceive: return L"ai_result_receive";
        case PerformanceStage::AiHitGrid: return L"ai_hit_grid";
        case PerformanceStage::AiTree: return L"ai_tree";
        case PerformanceStage::AiPaintBase: return L"ai_paint_base";
        case PerformanceStage::AiPaintDetail: return L"ai_paint_detail";
        case PerformanceStage::AiPaintOverlay: return L"ai_paint_overlay";
        case PerformanceStage::AiPaint: return L"ai_paint";
        case PerformanceStage::AiBitBlt: return L"ai_bitblt";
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

void PerformanceMetrics::SetEventSink(EventSink sink) noexcept {
    eventSink_.store(sink, std::memory_order_release);
}

bool PerformanceMetrics::EventSinkEnabled() const noexcept {
    return eventSink_.load(std::memory_order_acquire) != nullptr;
}

void PerformanceMetrics::EmitEvent(PerformanceStage stage, const std::wstring& context,
    const wchar_t* event, double milliseconds) const noexcept {
    const EventSink sink = eventSink_.load(std::memory_order_acquire);
    if (!sink || context.empty() || stage >= PerformanceStage::Count) return;
    try {
        std::wstringstream message;
        message << L"stage=" << StageName(stage) << L" event=" << event
            << L" qpc=" << QueryPerformanceTicks() << L" qpc_hz=" << QpcFrequency();
#ifdef _WIN32
        message << L" pid=" << GetCurrentProcessId() << L" tid=" << GetCurrentThreadId();
#endif
        message << L" ms=" << std::fixed << std::setprecision(3) << milliseconds
            << L" " << context;
        sink(L"STRUCTURED_EDIT_PHASE", message.str());
    } catch (...) {
        // Missing diagnostic evidence is not a successful measurement.
    }
}

ScopedPerformanceStage::ScopedPerformanceStage(PerformanceStage stage) noexcept
    : stage_(stage), started_(QueryPerformanceTicks()) {}

ScopedPerformanceStage::ScopedPerformanceStage(PerformanceStage stage, std::wstring_view context) noexcept
    : stage_(stage), started_(QueryPerformanceTicks()) {
    if (context.empty() || !PerformanceMetrics::Global().EventSinkEnabled()) return;
    try {
        context_.assign(context.data(), context.size());
    } catch (...) {
        return;
    }
    PerformanceMetrics::Global().EmitEvent(stage_, context_, L"begin");
}

ScopedPerformanceStage::~ScopedPerformanceStage() noexcept {
    const std::int64_t finished = QueryPerformanceTicks();
    if (started_ != 0 && finished >= started_) {
        PerformanceMetrics::Global().RecordTicks(stage_, finished - started_);
        PerformanceMetrics::Global().EmitEvent(stage_, context_, L"end",
            static_cast<double>(finished - started_) * 1000.0 / QpcFrequency());
    }
}

}  // namespace fasticc
