#include "preview_proxy.h"
#ifdef FASTICC_HAVE_OPENCV
#include <opencv2/imgproc.hpp>
#endif
#include "thread_pool.h"
#include "performance_metrics.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>

namespace fasticc {

PreviewUpgradePlan ResolvePreviewUpgradePlan(
    std::uint32_t decodedWidth,
    std::uint32_t decodedHeight,
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    float renderScale) noexcept {
    PreviewUpgradePlan plan{};
    const std::uint32_t decodedEdge = std::max(decodedWidth, decodedHeight);
    const std::uint32_t sourceEdge = std::max(sourceWidth, sourceHeight);
    if (decodedEdge == 0u || sourceEdge == 0u || decodedEdge >= sourceEdge ||
        !std::isfinite(renderScale) || renderScale <= 1.0f) {
        return plan;
    }

    const double sourcePixelScale =
        static_cast<double>(decodedEdge) * renderScale / sourceEdge;
    if (sourcePixelScale >= 0.90) {
        plan.request = true;
        plan.fullResolution = true;
        return plan;
    }

    const double demanded = std::ceil(decodedEdge * static_cast<double>(renderScale) * 1.10);
    if (demanded <= decodedEdge) return plan;
    constexpr std::uint32_t tier = 512u;
    const std::uint64_t rounded =
        (static_cast<std::uint64_t>(demanded) + tier - 1u) / tier * tier;
    if (rounded >= sourceEdge) {
        plan.request = true;
        plan.fullResolution = true;
        return plan;
    }
    plan.request = true;
    plan.maximumEdge = static_cast<std::uint32_t>(rounded);
    return plan;
}

std::uint32_t ResolvePreviewProxyEdge(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t viewportPixelWidth,
    std::uint32_t viewportPixelHeight,
    std::uint32_t maximumEdge) noexcept {
    if (sourceWidth == 0u || sourceHeight == 0u || maximumEdge == 0u) return 0u;
    const std::uint32_t sourceEdge = std::max(sourceWidth, sourceHeight);
    const std::uint32_t viewportEdge = std::max<std::uint32_t>(1u,
        std::max(viewportPixelWidth, viewportPixelHeight));
    return std::min(sourceEdge, std::min(maximumEdge, viewportEdge));
}

std::shared_ptr<DecodedImage> BuildPreviewProxy(
    const DecodedImage& source,
    std::uint32_t maximumEdge,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels) {
    ScopedPerformanceStage timing(PerformanceStage::Resize);
    if (source.width == 0u || source.height == 0u || maximumEdge == 0u) {
        return nullptr;
    }
    if ((source.height != 0u &&
         static_cast<std::size_t>(source.width) >
             (std::numeric_limits<std::size_t>::max)() / source.height) ||
        (static_cast<std::size_t>(source.width) * source.height >
             (std::numeric_limits<std::size_t>::max)() / 4u)) {
        return nullptr;
    }
    const std::size_t pixelCount = static_cast<std::size_t>(source.width) * source.height;
    const std::size_t expected = pixelCount * 4u;
    const bool hasWorking = source.srgbPixels.size() >= expected;
    const bool hasDisplay = source.displayPixels.size() >= expected;
    // An editor proxy is a Working/sRGB result. Never promote a monitor/display
    // buffer into srgbPixels merely because the real working buffer is absent.
    // Display-only fallbacks remain available to the presentation path when the
    // caller explicitly requests display pixels.
    if ((!produceDisplayPixels && !hasWorking) ||
        (produceDisplayPixels && !hasWorking && !hasDisplay)) {
        return nullptr;
    }
    if (shouldCancel && shouldCancel()) return nullptr;
    const std::uint32_t sourceEdge = std::max(source.width, source.height);

    const double scale = static_cast<double>(maximumEdge) / static_cast<double>(sourceEdge);
    const std::uint32_t width = std::max<std::uint32_t>(1u,
        sourceEdge <= maximumEdge
            ? source.width
            : static_cast<std::uint32_t>(std::llround(static_cast<double>(source.width) * scale)));
    const std::uint32_t height = std::max<std::uint32_t>(1u,
        sourceEdge <= maximumEdge
            ? source.height
            : static_cast<std::uint32_t>(std::llround(static_cast<double>(source.height) * scale)));
    const std::uint64_t bytes64 = static_cast<std::uint64_t>(width) * height * 4u;
    if (bytes64 > std::numeric_limits<std::size_t>::max()) return nullptr;

    auto result = std::make_shared<DecodedImage>();
    result->width = width;
    result->height = height;
    result->sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    result->sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    result->sourceGeometryVerified = source.sourceGeometryVerified;
    result->maximumDecodedEdge = sourceEdge <= maximumEdge
        ? (source.displayProxy
            ? (source.maximumDecodedEdge ? source.maximumDecodedEdge : sourceEdge) : 0u)
        : maximumEdge;
    result->outputWidth = source.outputWidth;
    result->outputHeight = source.outputHeight;
    result->editPreview = source.editPreview;
    result->recipeRevision = source.recipeRevision;
    result->usedEmbeddedIcc = source.usedEmbeddedIcc;
    result->ignoredBrokenIcc = source.ignoredBrokenIcc;
    result->sourceCmyk = source.sourceCmyk;
    result->fromRawPreview = source.fromRawPreview;
    result->fromPsdPreview = source.fromPsdPreview;
    result->sequenceProxy = source.sequenceProxy;
    result->displayProxy = source.displayProxy || sourceEdge > maximumEdge;
    result->progressiveDraft = source.progressiveDraft;
    result->firstFrameOnly = source.firstFrameOnly;
    result->animationSource = source.animationSource;

    const auto resizePixels = [&](const std::vector<BYTE>& input,
                                  std::vector<BYTE>& output) -> bool {
        output.clear();
        if (input.size() < expected) return false;
        if (sourceEdge <= maximumEdge) {
            output.assign(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(expected));
            return true;
        }

#ifdef FASTICC_HAVE_OPENCV
        // Pixels are premultiplied BGRA, so area resampling all four channels
        // together preserves alpha-edge colour and the PBGRA channel direction.
        // OpenCV is only an acceleration path; exceptions fall through to the
        // retained Qiewer resampler below.
        if (shouldCancel && shouldCancel()) return false;
        try {
            cv::Mat src(static_cast<int>(source.height), static_cast<int>(source.width), CV_8UC4,
                        const_cast<BYTE*>(input.data()));
            cv::Mat dst;
            cv::resize(src, dst, cv::Size(static_cast<int>(width), static_cast<int>(height)),
                       0.0, 0.0, cv::INTER_AREA);
            if (shouldCancel && shouldCancel()) return false;
            if (!dst.isContinuous()) dst = dst.clone();
            if (dst.isContinuous()) {
                output.assign(dst.data, dst.data + static_cast<std::ptrdiff_t>(bytes64));
                return true;
            }
        } catch (const cv::Exception&) {
            if (shouldCancel && shouldCancel()) return false;
        } catch (const std::bad_alloc&) {
            if (shouldCancel && shouldCancel()) return false;
        }
#endif

        struct AxisSample {
            std::uint32_t first = 0u;
            std::uint32_t second = 0u;
            std::uint32_t weight = 0u;
        };
        constexpr std::uint32_t kWeightOne = 65535u;
        const auto buildAxis = [](std::uint32_t sourceExtent, std::uint32_t targetExtent) {
            std::vector<AxisSample> samples(targetExtent);
            const double axisScale = static_cast<double>(sourceExtent) /
                static_cast<double>(targetExtent);
            for (std::uint32_t index = 0u; index < targetExtent; ++index) {
                const double sourcePosition = (static_cast<double>(index) + 0.5) * axisScale - 0.5;
                const int first = std::clamp(static_cast<int>(std::floor(sourcePosition)), 0,
                    static_cast<int>(sourceExtent) - 1);
                const int second = std::min(static_cast<int>(sourceExtent) - 1, first + 1);
                const double fraction = std::clamp(sourcePosition - first, 0.0, 1.0);
                samples[index] = AxisSample{
                    static_cast<std::uint32_t>(first),
                    static_cast<std::uint32_t>(second),
                    static_cast<std::uint32_t>(std::llround(fraction * kWeightOne))};
            }
            return samples;
        };
        const std::vector<AxisSample> xSamples = buildAxis(source.width, width);
        const std::vector<AxisSample> ySamples = buildAxis(source.height, height);

        output.resize(static_cast<std::size_t>(bytes64));
        std::atomic_bool cancelled{false};
        const auto scaleRows = [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t row = firstRow; row < lastRow; ++row) {
                if ((row & 31u) == 0u && shouldCancel && shouldCancel()) {
                    cancelled.store(true);
                    return;
                }
                const AxisSample& y = ySamples[row];
                const std::uint32_t inverseY = kWeightOne - y.weight;
                for (std::uint32_t x = 0u; x < width; ++x) {
                    const AxisSample& sample = xSamples[x];
                    const std::uint32_t inverseX = kWeightOne - sample.weight;
                    const std::size_t p00 = (static_cast<std::size_t>(y.first) * source.width + sample.first) * 4u;
                    const std::size_t p10 = (static_cast<std::size_t>(y.first) * source.width + sample.second) * 4u;
                    const std::size_t p01 = (static_cast<std::size_t>(y.second) * source.width + sample.first) * 4u;
                    const std::size_t p11 = (static_cast<std::size_t>(y.second) * source.width + sample.second) * 4u;
                    const std::size_t destination = (row * width + x) * 4u;
                    for (std::size_t channel = 0u; channel < 4u; ++channel) {
                        const std::uint32_t top = (static_cast<std::uint32_t>(input[p00 + channel]) * inverseX +
                            static_cast<std::uint32_t>(input[p10 + channel]) * sample.weight + kWeightOne / 2u) /
                            kWeightOne;
                        const std::uint32_t bottom = (static_cast<std::uint32_t>(input[p01 + channel]) * inverseX +
                            static_cast<std::uint32_t>(input[p11 + channel]) * sample.weight + kWeightOne / 2u) /
                            kWeightOne;
                        output[destination + channel] = static_cast<BYTE>(
                            (top * inverseY + bottom * y.weight + kWeightOne / 2u) / kWeightOne);
                    }
                }
            }
        };
        ParallelFor(0u, height, 32u, scaleRows, shouldCancel);
        if (cancelled.load() || (shouldCancel && shouldCancel())) {
            output.clear();
            return false;
        }
        return true;
    };

    if (hasWorking && !resizePixels(source.srgbPixels, result->srgbPixels)) return nullptr;
    if (produceDisplayPixels) {
        if (hasDisplay) {
            if (!resizePixels(source.displayPixels, result->displayPixels)) return nullptr;
            result->displayColor = source.displayColor;
        } else if (hasWorking) {
            result->displayPixels = result->srgbPixels;
            result->displayColor = {ColorState::Working, ColorEncoding::SRGB,
                {ColorProfileKind::StandardSRGB, "sRGB"}};
        }
    }
    return result;
}


std::shared_ptr<DecodedImage> BuildPreviewRegionProxy(
    const DecodedImage& source, PreviewRegion region, std::uint32_t maximumEdge,
    const std::function<bool()>& shouldCancel) {
    if (!maximumEdge || !region.width || !region.height || region.x >= source.width || region.y >= source.height ||
        static_cast<std::uint64_t>(source.width) * source.height > (std::numeric_limits<std::size_t>::max)() / 4u ||
        region.width > source.width - region.x || region.height > source.height - region.y ||
        static_cast<std::uint64_t>(source.width) * source.height * 4u > source.srgbPixels.size() ||
        (shouldCancel && shouldCancel())) return {};
    if (region.x == 0u && region.y == 0u && region.width == source.width && region.height == source.height)
        return BuildPreviewProxy(source, maximumEdge, shouldCancel, false);
    // Copy only visible rows, without cloning the full source/display/animation.
    DecodedImage cropped;
    cropped.width = region.width;
    cropped.height = region.height;
    cropped.sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    cropped.sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    cropped.usedEmbeddedIcc = source.usedEmbeddedIcc;
    cropped.ignoredBrokenIcc = source.ignoredBrokenIcc;
    cropped.sourceCmyk = source.sourceCmyk;
    cropped.fromRawPreview = source.fromRawPreview;
    cropped.fromPsdPreview = source.fromPsdPreview;
    cropped.displayProxy = true;
    cropped.outputWidth = source.outputWidth;
    cropped.outputHeight = source.outputHeight;
    cropped.editPreview = source.editPreview;
    cropped.recipeRevision = source.recipeRevision;
    cropped.sequenceProxy = source.sequenceProxy;
    cropped.progressiveDraft = source.progressiveDraft;
    cropped.firstFrameOnly = source.firstFrameOnly;
    cropped.animationSource = source.animationSource;
    cropped.srgbPixels.resize(static_cast<std::size_t>(region.width) * region.height * 4u);
    const std::size_t rowBytes = static_cast<std::size_t>(region.width) * 4u;
    for (std::uint32_t y = 0u; y < region.height; ++y) {
        if (shouldCancel && shouldCancel()) return {};
        std::memcpy(cropped.srgbPixels.data() + y * rowBytes,
            source.srgbPixels.data() + (static_cast<std::size_t>(region.y + y) * source.width + region.x) * 4u,
            rowBytes);
    }
    return BuildPreviewProxy(cropped, maximumEdge, shouldCancel, false);
}

std::shared_ptr<const DecodedImage> InteractionPreviewInput::Resolve(
    const std::function<bool()>& shouldCancel) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shouldCancel && shouldCancel()) return {};
    if (!image_ && source) image_ = BuildPreviewRegionProxy(*source, region, maximumEdge, shouldCancel);
    return image_;
}

}  // namespace fasticc
