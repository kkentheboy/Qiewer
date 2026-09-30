#include "restore_pipeline.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <limits>
#include <vector>

namespace restore {

std::string inferDeviceClass(const SourceMetadata& metadata) {
    if (metadata.jpeg_app_segments.empty()) return "unknown";
    std::string bytes(reinterpret_cast<const char*>(metadata.jpeg_app_segments.data()), metadata.jpeg_app_segments.size());
    std::transform(bytes.begin(), bytes.end(), bytes.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto containsAny = [&](const std::vector<std::string>& needles) {
        for (const auto& needle : needles) if (bytes.find(needle) != std::string::npos) return true;
        return false;
    };
    static const std::vector<std::string> phone = {
        "iphone", "google pixel", "galaxy s", "galaxy a", "sm-s", "sm-a", "sm-g",
        "xiaomi", "redmi", "poco", "oppo", "oneplus", "vivo", "huawei", "honor",
        "xperia", "motorola", "nothing phone", "realme"
    };
    static const std::vector<std::string> camera = {
        "canon", "nikon", "fujifilm", "ilce-", "lumix", "olympus", "om system",
        "pentax", "hasselblad", "phase one", "leica", "sigma fp", "ricoh gr"
    };
    if (containsAny(phone)) return "phone";
    if (containsAny(camera)) return "camera";
    return "unknown";
}

WorkloadSentinels sampleWorkloadSentinels(const cv::Mat& source) {
    WorkloadSentinels out;
    if (source.empty()) return out;

    const int patch = std::max(1, std::min({192, source.cols, source.rows}));
    std::vector<cv::Vec2f> chroma_means;
    chroma_means.reserve(9);
    float min_l = std::numeric_limits<float>::infinity();
    float max_l = -std::numeric_limits<float>::infinity();

    for (int gy = 0; gy < 3; ++gy) {
        for (int gx = 0; gx < 3; ++gx) {
            const int cx = static_cast<int>((static_cast<long long>(2 * gx + 1) * source.cols) / 6);
            const int cy = static_cast<int>((static_cast<long long>(2 * gy + 1) * source.rows) / 6);
            const int x0 = std::clamp(cx - patch / 2, 0, std::max(0, source.cols - patch));
            const int y0 = std::clamp(cy - patch / 2, 0, std::max(0, source.rows - patch));
            const cv::Mat roi = source(cv::Rect(x0, y0, patch, patch));

            double scale = 1.0;
            if (roi.depth() == CV_8U) scale = 1.0 / 255.0;
            else if (roi.depth() == CV_16U) scale = 1.0 / 65535.0;
            cv::Mat f;
            roi.convertTo(f, CV_32F, scale);
            cv::Mat bgr;
            if (f.channels() == 4) cv::cvtColor(f, bgr, cv::COLOR_BGRA2BGR);
            else if (f.channels() == 1) cv::cvtColor(f, bgr, cv::COLOR_GRAY2BGR);
            else bgr = f;
            cv::min(bgr, 1.0, bgr);
            cv::max(bgr, 0.0, bgr);

            cv::Mat lab;
            cv::cvtColor(bgr, lab, cv::COLOR_BGR2Lab);
            const cv::Scalar lm = cv::mean(lab);
            min_l = std::min(min_l, static_cast<float>(lm[0]));
            max_l = std::max(max_l, static_cast<float>(lm[0]));
            chroma_means.emplace_back(static_cast<float>(lm[1]), static_cast<float>(lm[2]));

            cv::Mat gray, smooth, residual;
            cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);

            cv::Mat detailBase, detailGx, detailGy, detailMag;
            cv::GaussianBlur(gray, detailBase, cv::Size(), 0.55, 0.55, cv::BORDER_REFLECT101);
            cv::Sobel(detailBase, detailGx, CV_32F, 1, 0, 3, 0.125, 0.0, cv::BORDER_REFLECT101);
            cv::Sobel(detailBase, detailGy, CV_32F, 0, 1, 3, 0.125, 0.0, cv::BORDER_REFLECT101);
            cv::magnitude(detailGx, detailGy, detailMag);
            cv::Mat detailMask;
            cv::compare(detailMag, 0.020, detailMask, cv::CMP_GE);
            const float detailDensity = static_cast<float>(cv::countNonZero(detailMask)) /
                                        static_cast<float>(std::max<std::size_t>(1, detailMag.total()));
            out.detail_density_peak = std::max(out.detail_density_peak, detailDensity);

            cv::Mat half, restored, halfLoss;
            cv::resize(detailBase, half,
                       cv::Size(std::max(1, detailBase.cols / 2), std::max(1, detailBase.rows / 2)),
                       0.0, 0.0, cv::INTER_AREA);
            cv::resize(half, restored, detailBase.size(), 0.0, 0.0, cv::INTER_CUBIC);
            cv::absdiff(detailBase, restored, halfLoss);
            const float loss = static_cast<float>(cv::mean(halfLoss)[0]);
            out.halfscale_loss_peak = std::max(out.halfscale_loss_peak, loss);
            const float detailScore = std::clamp(0.65f * (loss / 0.0065f) +
                                                 0.35f * (detailDensity / 0.10f), 0.0f, 1.0f);
            out.effective_detail_score = std::max(out.effective_detail_score, detailScore);

            cv::GaussianBlur(gray, smooth, cv::Size(), 0.8, 0.8, cv::BORDER_REFLECT101);
            cv::absdiff(gray, smooth, residual);
            out.noise_max = std::max(out.noise_max, static_cast<float>(cv::mean(residual)[0]));

            cv::Mat hi, lo;
            cv::compare(gray, 0.985, hi, cv::CMP_GE);
            cv::compare(gray, 0.015, lo, cv::CMP_LE);
            const float inv_n = 1.0f / static_cast<float>(std::max<std::size_t>(1, gray.total()));
            out.highlight_max = std::max(out.highlight_max, static_cast<float>(cv::countNonZero(hi)) * inv_n);
            out.shadow_max = std::max(out.shadow_max, static_cast<float>(cv::countNonZero(lo)) * inv_n);
        }
    }

    cv::Vec2f center(0.0f, 0.0f);
    for (const auto& v : chroma_means) center += v;
    if (!chroma_means.empty()) center *= 1.0f / static_cast<float>(chroma_means.size());
    for (const auto& v : chroma_means) {
        const cv::Vec2f d = v - center;
        out.chroma_spread = std::max(out.chroma_spread, std::sqrt(d[0] * d[0] + d[1] * d[1]));
    }
    if (std::isfinite(min_l) && std::isfinite(max_l)) out.luma_spread = max_l - min_l;

    out.local_risk = out.chroma_spread >= 5.0f ||
                     out.noise_max >= 0.025f ||
                     out.highlight_max >= 0.30f ||
                     out.shadow_max >= 0.45f ||
                     (out.luma_spread >= 28.0f && (out.highlight_max >= 0.08f || out.shadow_max >= 0.20f));
    out.low_effective_detail = out.effective_detail_score <= 0.48f &&
                               out.halfscale_loss_peak <= 0.0048f &&
                               out.detail_density_peak <= 0.075f &&
                               out.noise_max <= 0.018f;
    return out;
}

cv::Mat processProductionImage(const cv::Mat& bgr,
                               const SourceMetadata& metadata,
                               const ProductionSettings& settings,
                               ProcessStats& stats,
                               ProductionDiagnostics& diagnostics,
                               std::string& error) {
    diagnostics = {};
    if (bgr.empty()) {
        error = "empty input image";
        return {};
    }

    diagnostics.repair_plan = analyzeRepairPlan(bgr, 512);
    diagnostics.repair_control = selectRepairPlanControl(diagnostics.repair_plan);
    diagnostics.workload = sampleWorkloadSentinels(bgr);
    diagnostics.workload.device_class = inferDeviceClass(metadata);

    Options opt;
    opt.backend = settings.backend;
    opt.enable_skin_v5 = settings.enable_skin_v5;
    opt.enable_scene = settings.enable_scene;
    opt.enable_gamut_guard = settings.enable_gamut_guard;
    opt.enable_chroma_only = settings.enable_chroma_only;
    opt.force_v65_baseline = settings.force_v65_baseline;
    opt.stop_after_tone = settings.stop_after_tone;
    opt.stop_after_dab = settings.stop_after_dab;
    opt.checkpoint_dir = settings.checkpoint_dir;
    opt.cascade_root = settings.cascade_root;
    opt.stage_callback = settings.stage_callback;

    const bool production_control = !settings.force_v65_baseline &&
                                    !settings.stop_after_tone &&
                                    !settings.stop_after_dab;
    opt.enable_repair_plan_control = production_control && diagnostics.repair_control.eligible;
    opt.repair_plan_control_route = diagnostics.repair_control.route;

    const double megapixels = static_cast<double>(bgr.rows) * static_cast<double>(bgr.cols) / 1.0e6;
    const bool production_preflight = megapixels > 8.0 && production_control;
    opt.enable_workload_shadow = production_preflight;
    opt.workload_local_risk = diagnostics.workload.local_risk;

    const bool low_detail_phone_critical_risk =
        diagnostics.workload.noise_max >= 0.025f ||
        (diagnostics.workload.highlight_max >= 0.30f && diagnostics.workload.shadow_max >= 0.45f) ||
        (diagnostics.workload.luma_spread >= 35.0f && diagnostics.workload.highlight_max >= 0.15f &&
         diagnostics.workload.shadow_max >= 0.30f);
    opt.workload_scheduler_local_risk =
        (diagnostics.workload.device_class == "phone" && diagnostics.workload.low_effective_detail)
            ? low_detail_phone_critical_risk
            : diagnostics.workload.local_risk;
    opt.workload_device_class = diagnostics.workload.device_class;
    opt.workload_effective_detail_score = diagnostics.workload.effective_detail_score;
    opt.workload_halfscale_loss_peak = diagnostics.workload.halfscale_loss_peak;
    opt.workload_detail_density_peak = diagnostics.workload.detail_density_peak;
    opt.workload_low_effective_detail = diagnostics.workload.low_effective_detail;
    opt.enable_large_mp_scheduler = settings.enable_large_mp_scheduler && production_preflight;

    return processImage(bgr, opt, stats, error);
}

} // namespace restore
