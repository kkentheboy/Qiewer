#include "auto_optimize.h"
#include "restore_engine.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fasticc {

bool BuildLegacyAutoOptimizePlan(
    const DecodedImage& source,
    AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel);

namespace {

inline float Clamp01(float value) { return std::clamp(value, 0.0f, 1.0f); }

inline float SrgbToLinear(float value) {
    value = Clamp01(value);
    return value <= 0.04045f
        ? value / 12.92f
        : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

inline float LinearToSrgb(float value) {
    value = std::max(0.0f, value);
    return value <= 0.0031308f
        ? 12.92f * value
        : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

inline BYTE UnpremultiplyByte(BYTE premultiplied, BYTE alpha) {
    if (alpha == 0u) return 0u;
    return static_cast<BYTE>(std::clamp(
        (static_cast<int>(premultiplied) * 255 + static_cast<int>(alpha) / 2) /
            static_cast<int>(alpha),
        0, 255));
}

inline BYTE PremultiplyByte(BYTE straight, BYTE alpha) {
    return static_cast<BYTE>(
        (static_cast<unsigned>(straight) * static_cast<unsigned>(alpha) + 127u) / 255u);
}

inline float LinearChannel(BYTE premultiplied, BYTE alpha) {
    if (alpha == 0u) return 0.0f;
    return SrgbToLinear(
        static_cast<float>(UnpremultiplyByte(premultiplied, alpha)) / 255.0f);
}

inline BYTE PremultiplyChannel(float srgb, BYTE alpha) {
    const int straight = static_cast<int>(
        std::lround(Clamp01(srgb) * 255.0f));
    return PremultiplyByte(
        static_cast<BYTE>(std::clamp(straight, 0, 255)), alpha);
}

void CopyStaticImageMetadata(const DecodedImage& source, DecodedImage& target) {
    target.width = source.width;
    target.height = source.height;
    target.sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    target.sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    target.maximumDecodedEdge = source.maximumDecodedEdge;
    target.outputWidth = source.outputWidth;
    target.outputHeight = source.outputHeight;
    target.editPreview = source.editPreview;
    target.recipeRevision = source.recipeRevision;
    target.usedEmbeddedIcc = source.usedEmbeddedIcc;
    target.ignoredBrokenIcc = source.ignoredBrokenIcc;
    target.fromRawPreview = source.fromRawPreview;
    target.fromPsdPreview = source.fromPsdPreview;
    target.sequenceProxy = source.sequenceProxy;
    target.displayProxy = source.displayProxy;
    target.animationSource = source.animationSource;
}

const std::vector<BYTE>* SourcePixels(const DecodedImage& source) {
    if (!source.srgbPixels.empty()) return &source.srgbPixels;
    if (!source.displayPixels.empty()) return &source.displayPixels;
    return nullptr;
}

bool ValidateSource(const DecodedImage& source) {
    const auto* pixels = SourcePixels(source);
    if (!pixels || source.width == 0u || source.height == 0u) return false;
    const std::uint64_t required =
        static_cast<std::uint64_t>(source.width) * source.height * 4ull;
    return required <= static_cast<std::uint64_t>(SIZE_MAX) &&
        pixels->size() == static_cast<std::size_t>(required);
}

struct VisibleRegion {
    BYTE alphaThreshold = 32u;
    cv::Rect bounds{};
    std::size_t visibleCount = 0u;
    bool fullFrame = false;
};

bool FindVisibleRegion(const DecodedImage& source, VisibleRegion& region) {
    region = VisibleRegion{};
    const auto* pixels = SourcePixels(source);
    if (!pixels || source.width == 0u || source.height == 0u) return false;

    std::size_t primaryCount = 0u;
    for (std::size_t offset = 3u; offset < pixels->size(); offset += 4u) {
        if ((*pixels)[offset] >= 32u) ++primaryCount;
    }
    if (primaryCount < 16u) return false;

    region.alphaThreshold = primaryCount >= 256u ? 32u : 2u;
    int minX = static_cast<int>(source.width);
    int minY = static_cast<int>(source.height);
    int maxX = -1;
    int maxY = -1;
    for (unsigned int y = 0; y < source.height; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * source.width * 4u;
        for (unsigned int x = 0; x < source.width; ++x) {
            const BYTE alpha =
                (*pixels)[row + static_cast<std::size_t>(x) * 4u + 3u];
            if (alpha < region.alphaThreshold) continue;
            ++region.visibleCount;
            minX = std::min(minX, static_cast<int>(x));
            minY = std::min(minY, static_cast<int>(y));
            maxX = std::max(maxX, static_cast<int>(x));
            maxY = std::max(maxY, static_cast<int>(y));
        }
    }

    if (region.visibleCount < 16u || maxX < minX || maxY < minY) return false;
    region.bounds = cv::Rect(
        minX, minY, maxX - minX + 1, maxY - minY + 1);
    region.fullFrame =
        region.bounds.x == 0 && region.bounds.y == 0 &&
        region.bounds.width == static_cast<int>(source.width) &&
        region.bounds.height == static_cast<int>(source.height) &&
        region.visibleCount ==
            static_cast<std::size_t>(source.width) * source.height;
    return true;
}

cv::Mat ToStraightBgr8(const DecodedImage& source) {
    const auto* pixels = SourcePixels(source);
    if (!pixels) return {};
    cv::Mat output(
        static_cast<int>(source.height),
        static_cast<int>(source.width),
        CV_8UC3);
    for (int y = 0; y < output.rows; ++y) {
        cv::Vec3b* destination = output.ptr<cv::Vec3b>(y);
        const std::size_t row =
            static_cast<std::size_t>(y) * source.width * 4u;
        for (int x = 0; x < output.cols; ++x) {
            const std::size_t offset =
                row + static_cast<std::size_t>(x) * 4u;
            const BYTE alpha = (*pixels)[offset + 3u];
            destination[x][0] = UnpremultiplyByte((*pixels)[offset + 0u], alpha);
            destination[x][1] = UnpremultiplyByte((*pixels)[offset + 1u], alpha);
            destination[x][2] = UnpremultiplyByte((*pixels)[offset + 2u], alpha);
        }
    }
    return output;
}

std::shared_ptr<DecodedImage> FromStraightBgr8(
    const DecodedImage& source,
    const cv::Mat& bgr,
    bool produceDisplayPixels) {
    if (bgr.empty() || bgr.type() != CV_8UC3 ||
        bgr.cols != static_cast<int>(source.width) ||
        bgr.rows != static_cast<int>(source.height)) return nullptr;

    const auto* input = SourcePixels(source);
    if (!input) return nullptr;

    auto output = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(source, *output);
    output->srgbPixels.resize(input->size());
    for (int y = 0; y < bgr.rows; ++y) {
        const cv::Vec3b* sourceRow = bgr.ptr<cv::Vec3b>(y);
        const std::size_t row =
            static_cast<std::size_t>(y) * source.width * 4u;
        for (int x = 0; x < bgr.cols; ++x) {
            const std::size_t offset =
                row + static_cast<std::size_t>(x) * 4u;
            const BYTE alpha = (*input)[offset + 3u];
            output->srgbPixels[offset + 0u] =
                PremultiplyByte(sourceRow[x][0], alpha);
            output->srgbPixels[offset + 1u] =
                PremultiplyByte(sourceRow[x][1], alpha);
            output->srgbPixels[offset + 2u] =
                PremultiplyByte(sourceRow[x][2], alpha);
            output->srgbPixels[offset + 3u] = alpha;
        }
    }
    if (produceDisplayPixels) output->displayPixels = output->srgbPixels;
    return output;
}

cv::Mat ToFloatBgr(const cv::Mat& bgr8) {
    cv::Mat result;
    bgr8.convertTo(result, CV_32FC3, 1.0 / 255.0);
    return result;
}

cv::Mat MakeLuminanceOnlyTarget(
    const cv::Mat& sourceBgr8,
    const cv::Mat& targetBgr8) {
    cv::Mat sourceLab;
    cv::Mat targetLab;
    cv::cvtColor(ToFloatBgr(sourceBgr8), sourceLab, cv::COLOR_BGR2Lab);
    cv::cvtColor(ToFloatBgr(targetBgr8), targetLab, cv::COLOR_BGR2Lab);
    std::vector<cv::Mat> sourceChannels;
    std::vector<cv::Mat> targetChannels;
    cv::split(sourceLab, sourceChannels);
    cv::split(targetLab, targetChannels);
    targetChannels[0].copyTo(sourceChannels[0]);
    cv::merge(sourceChannels, sourceLab);
    cv::Mat bgrFloat;
    cv::Mat bgr8;
    cv::cvtColor(sourceLab, bgrFloat, cv::COLOR_Lab2BGR);
    bgrFloat.convertTo(bgr8, CV_8UC3, 255.0);
    return bgr8;
}

struct RestoreRun {
    cv::Mat sourceBgr;
    cv::Mat targetBgr;
    RestoreSdkDiagnostics diagnostics;
};

RestoreSdkRunStatus RunRestore(
    const DecodedImage& source,
    const std::function<bool()>& shouldCancel,
    RestoreRun& run) {
    if (!ValidateSource(source)) return RestoreSdkRunStatus::Failed;
    if (shouldCancel && shouldCancel()) return RestoreSdkRunStatus::Cancelled;

    VisibleRegion visible;
    if (!FindVisibleRegion(source, visible)) {
        return RestoreSdkRunStatus::Failed;
    }

    run.sourceBgr = ToStraightBgr8(source);
    if (run.sourceBgr.empty()) return RestoreSdkRunStatus::Failed;

    cv::Mat restoreInput;
    cv::Mat validMask;
    if (visible.fullFrame) {
        restoreInput = run.sourceBgr;
    } else {
        // Qiewer owns transparency semantics. Transparent canvas pixels must not
        // become Restore statistics; this host-only normalization is not algorithm
        // authority and is reversed before the result enters DocumentSession.
        restoreInput = run.sourceBgr(visible.bounds).clone();
        validMask = cv::Mat(
            visible.bounds.height, visible.bounds.width, CV_8U, cv::Scalar(0));
        const auto* pixels = SourcePixels(source);
        cv::Vec3d sum(0.0, 0.0, 0.0);
        std::size_t count = 0u;

        for (int y = 0; y < visible.bounds.height; ++y) {
            cv::Vec3b* row = restoreInput.ptr<cv::Vec3b>(y);
            unsigned char* mask = validMask.ptr<unsigned char>(y);
            const int sourceY = visible.bounds.y + y;
            for (int x = 0; x < visible.bounds.width; ++x) {
                const int sourceX = visible.bounds.x + x;
                const std::size_t offset =
                    (static_cast<std::size_t>(sourceY) * source.width +
                     static_cast<unsigned>(sourceX)) * 4u;
                if ((*pixels)[offset + 3u] < visible.alphaThreshold) continue;
                mask[x] = 255u;
                sum += cv::Vec3d(row[x]);
                ++count;
            }
        }

        const cv::Vec3b fill = count
            ? cv::Vec3b(
                static_cast<unsigned char>(std::lround(sum[0] / count)),
                static_cast<unsigned char>(std::lround(sum[1] / count)),
                static_cast<unsigned char>(std::lround(sum[2] / count)))
            : cv::Vec3b(0, 0, 0);
        for (int y = 0; y < restoreInput.rows; ++y) {
            cv::Vec3b* row = restoreInput.ptr<cv::Vec3b>(y);
            const unsigned char* mask = validMask.ptr<unsigned char>(y);
            for (int x = 0; x < restoreInput.cols; ++x) {
                if (mask[x] == 0u) row[x] = fill;
            }
        }
    }

    cv::Mat processed;
    const RestoreSdkRunStatus status = ProcessRestoreSdkBgr8(
        restoreInput, processed, run.diagnostics, shouldCancel);
    if (status != RestoreSdkRunStatus::Success) return status;
    if (shouldCancel && shouldCancel()) return RestoreSdkRunStatus::Cancelled;

    if (visible.fullFrame) {
        run.targetBgr = processed;
    } else {
        run.targetBgr = run.sourceBgr.clone();
        const auto* pixels = SourcePixels(source);
        for (int y = 0; y < visible.bounds.height; ++y) {
            const cv::Vec3b* sourceRow = processed.ptr<cv::Vec3b>(y);
            cv::Vec3b* destination =
                run.targetBgr.ptr<cv::Vec3b>(visible.bounds.y + y) +
                visible.bounds.x;
            const int sourceY = visible.bounds.y + y;
            for (int x = 0; x < visible.bounds.width; ++x) {
                const int sourceX = visible.bounds.x + x;
                const std::size_t offset =
                    (static_cast<std::size_t>(sourceY) * source.width +
                     static_cast<unsigned>(sourceX)) * 4u;
                if ((*pixels)[offset + 3u] >= visible.alphaThreshold) {
                    destination[x] = sourceRow[x];
                }
            }
        }
    }
    return RestoreSdkRunStatus::Success;
}

std::shared_ptr<DecodedImage> ComposeLab(
    const DecodedImage& original,
    const DecodedImage& luminanceOptimized,
    const DecodedImage& colorOptimized,
    float luminanceStrength,
    float colorStrength,
    bool produceDisplayPixels) {
    if (!ValidateSource(original) ||
        !ValidateSource(luminanceOptimized) ||
        !ValidateSource(colorOptimized) ||
        original.width != luminanceOptimized.width ||
        original.height != luminanceOptimized.height ||
        original.width != colorOptimized.width ||
        original.height != colorOptimized.height) return nullptr;

    luminanceStrength = Clamp01(luminanceStrength);
    colorStrength = Clamp01(colorStrength);

    // Product default is the exact official Restore SDK result. No host Lab
    // round-trip is allowed to change bytes when both Qiewer strengths are 100%.
    if (luminanceStrength >= 0.999999f && colorStrength >= 0.999999f) {
        auto exact = std::make_shared<DecodedImage>(colorOptimized);
        if (!produceDisplayPixels) exact->displayPixels.clear();
        else if (exact->displayPixels.empty()) exact->displayPixels = exact->srgbPixels;
        return exact;
    }

    const cv::Mat source8 = ToStraightBgr8(original);
    const cv::Mat luminance8 = ToStraightBgr8(luminanceOptimized);
    const cv::Mat color8 = ToStraightBgr8(colorOptimized);
    if (source8.empty() || luminance8.empty() || color8.empty()) return nullptr;

    cv::Mat sourceLab;
    cv::Mat luminanceLab;
    cv::Mat colorLab;
    cv::cvtColor(ToFloatBgr(source8), sourceLab, cv::COLOR_BGR2Lab);
    cv::cvtColor(ToFloatBgr(luminance8), luminanceLab, cv::COLOR_BGR2Lab);
    cv::cvtColor(ToFloatBgr(color8), colorLab, cv::COLOR_BGR2Lab);

    cv::parallel_for_(cv::Range(0, sourceLab.rows), [&](const cv::Range& range) {
        for (int y = range.start; y < range.end; ++y) {
            cv::Vec3f* sourceRow = sourceLab.ptr<cv::Vec3f>(y);
            const cv::Vec3f* luminanceRow = luminanceLab.ptr<cv::Vec3f>(y);
            const cv::Vec3f* colorRow = colorLab.ptr<cv::Vec3f>(y);
            for (int x = 0; x < sourceLab.cols; ++x) {
                sourceRow[x][0] +=
                    (luminanceRow[x][0] - sourceRow[x][0]) * luminanceStrength;
                sourceRow[x][1] +=
                    (colorRow[x][1] - sourceRow[x][1]) * colorStrength;
                sourceRow[x][2] +=
                    (colorRow[x][2] - sourceRow[x][2]) * colorStrength;
            }
        }
    });

    cv::Mat bgrFloat;
    cv::Mat bgr8;
    cv::cvtColor(sourceLab, bgrFloat, cv::COLOR_Lab2BGR);
    bgrFloat.convertTo(bgr8, CV_8UC3, 255.0);
    return FromStraightBgr8(original, bgr8, produceDisplayPixels);
}

void BlendPixelBuffers(
    const std::vector<BYTE>& source,
    const std::vector<BYTE>& target,
    float strength,
    std::vector<BYTE>& output) {
    output.resize(source.size());
    for (std::size_t offset = 0u; offset + 3u < source.size(); offset += 4u) {
        const BYTE sourceAlpha = source[offset + 3u];
        const BYTE targetAlpha = target[offset + 3u];
        const BYTE outputAlpha = static_cast<BYTE>(std::lround(std::clamp(
            sourceAlpha * (1.0f - strength) + targetAlpha * strength,
            0.0f, 255.0f)));
        for (std::size_t channel = 0u; channel < 3u; ++channel) {
            const float left = LinearChannel(source[offset + channel], sourceAlpha);
            const float right = LinearChannel(target[offset + channel], targetAlpha);
            output[offset + channel] = PremultiplyChannel(
                LinearToSrgb(left * (1.0f - strength) + right * strength),
                outputAlpha);
        }
        output[offset + 3u] = outputAlpha;
    }
}

} // namespace

bool BuildAutoOptimizePlan(
    const DecodedImage& source,
    AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel) {
    if (!ValidateSource(source) || (shouldCancel && shouldCancel())) return false;

    // The legacy analyzer remains metadata/UI provenance only. Official Restore SDK
    // owns every Auto Optimize output pixel.
    if (!BuildLegacyAutoOptimizePlan(source, plan, shouldCancel)) return false;
    plan.restoreEngineActive = true;
    plan.mode = "restore_sdk_1_1";
    return true;
}

bool BuildAutoOptimizeComponents(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    std::shared_ptr<DecodedImage>& luminanceOptimized,
    std::shared_ptr<DecodedImage>& colorOptimized,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels) {
    luminanceOptimized.reset();
    colorOptimized.reset();
    if (!plan.restoreEngineActive) return false;

    RestoreRun run;
    const RestoreSdkRunStatus status = RunRestore(source, shouldCancel, run);
    if (status == RestoreSdkRunStatus::Cancelled) return false;

    if (status != RestoreSdkRunStatus::Success) {
        // SDK/runtime failure is fail-open to the exact current source. It must not
        // expose a partial SDK result or turn a recoverable runtime issue into a
        // destructive edit failure.
        const cv::Mat sourceBgr = ToStraightBgr8(source);
        if (sourceBgr.empty()) return false;
        colorOptimized = FromStraightBgr8(
            source, sourceBgr, produceDisplayPixels);
        luminanceOptimized = FromStraightBgr8(
            source, sourceBgr, produceDisplayPixels);
        return static_cast<bool>(colorOptimized && luminanceOptimized);
    }

    colorOptimized = FromStraightBgr8(
        source, run.targetBgr, produceDisplayPixels);
    if (!colorOptimized) return false;
    const cv::Mat luminanceTarget =
        MakeLuminanceOnlyTarget(run.sourceBgr, run.targetBgr);
    luminanceOptimized = FromStraightBgr8(
        source, luminanceTarget, produceDisplayPixels);
    return static_cast<bool>(luminanceOptimized);
}

std::shared_ptr<DecodedImage> ComposeAutoOptimizeComponents(
    const DecodedImage& original,
    const DecodedImage& luminanceOptimized,
    const DecodedImage& colorOptimized,
    float luminanceStrength,
    float colorStrength,
    bool produceDisplayPixels) {
    return ComposeLab(
        original, luminanceOptimized, colorOptimized,
        luminanceStrength, colorStrength, produceDisplayPixels);
}

std::shared_ptr<DecodedImage> ApplyAutoOptimizeSplit(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float luminanceStrength,
    float colorStrength,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels) {
    std::shared_ptr<DecodedImage> luminance;
    std::shared_ptr<DecodedImage> color;
    if (!BuildAutoOptimizeComponents(
            source, plan, luminance, color, shouldCancel, produceDisplayPixels)) {
        return nullptr;
    }
    if (shouldCancel && shouldCancel()) return nullptr;
    return ComposeLab(
        source, *luminance, *color,
        luminanceStrength, colorStrength, produceDisplayPixels);
}

std::shared_ptr<DecodedImage> ApplyAutoOptimize(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float strength,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels) {
    return ApplyAutoOptimizeSplit(
        source, plan, strength, strength, shouldCancel, produceDisplayPixels);
}

std::shared_ptr<DecodedImage> BlendImages(
    const DecodedImage& original,
    const DecodedImage& optimized,
    float strength,
    bool produceDisplayPixels) {
    if (original.width != optimized.width ||
        original.height != optimized.height) return nullptr;
    const auto* source = SourcePixels(original);
    const auto* target = SourcePixels(optimized);
    if (!source || !target || source->size() != target->size()) return nullptr;

    auto result = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(original, *result);
    strength = Clamp01(strength);
    BlendPixelBuffers(*source, *target, strength, result->srgbPixels);
    if (produceDisplayPixels) result->displayPixels = result->srgbPixels;
    return result;
}

} // namespace fasticc
