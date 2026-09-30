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
    const auto& input = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    const std::size_t expected = static_cast<std::size_t>(source.width) * source.height * 4u;
    if (source.width == 0u || source.height == 0u || input.size() < expected || maximumEdge == 0u) {
        return nullptr;
    }
    if (shouldCancel && shouldCancel()) return nullptr;
    const std::uint32_t sourceEdge = std::max(source.width, source.height);
    if (sourceEdge <= maximumEdge) {
        auto copy = std::make_shared<DecodedImage>();
        copy->width = source.width;
        copy->height = source.height;
        copy->sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
        copy->sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
        copy->maximumDecodedEdge = source.displayProxy
            ? (source.maximumDecodedEdge ? source.maximumDecodedEdge : sourceEdge) : 0u;
        copy->outputWidth = source.outputWidth;
        copy->outputHeight = source.outputHeight;
        copy->editPreview = source.editPreview;
        copy->recipeRevision = source.recipeRevision;
        copy->usedEmbeddedIcc = source.usedEmbeddedIcc;
        copy->ignoredBrokenIcc = source.ignoredBrokenIcc;
        copy->fromRawPreview = source.fromRawPreview;
        copy->fromPsdPreview = source.fromPsdPreview;
        copy->sequenceProxy = source.sequenceProxy;
        copy->displayProxy = source.displayProxy;
        copy->animationSource = source.animationSource;
        copy->srgbPixels.assign(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(expected));
        if (produceDisplayPixels) copy->displayPixels = copy->srgbPixels;
        return copy;
    }

    const double scale = static_cast<double>(maximumEdge) / static_cast<double>(sourceEdge);
    const std::uint32_t width = std::max<std::uint32_t>(1u,
        static_cast<std::uint32_t>(std::llround(static_cast<double>(source.width) * scale)));
    const std::uint32_t height = std::max<std::uint32_t>(1u,
        static_cast<std::uint32_t>(std::llround(static_cast<double>(source.height) * scale)));
    const std::uint64_t bytes64 = static_cast<std::uint64_t>(width) * height * 4u;
    if (bytes64 > std::numeric_limits<std::size_t>::max()) return nullptr;

#ifdef FASTICC_HAVE_OPENCV
    // Pixels are already premultiplied BGRA, so area resampling all four channels together
    // preserves alpha-edge colour while using OpenCV's SIMD/threaded downscale path.
    // OpenCV is an acceleration path, not a new failure owner: allocation/codec/runtime
    // exceptions fall through to the retained Qiewer resampler below.
    if (shouldCancel && shouldCancel()) return nullptr;
    try {
        cv::Mat src(static_cast<int>(source.height), static_cast<int>(source.width), CV_8UC4,
                    const_cast<BYTE*>(input.data()));
        cv::Mat dst;
        cv::resize(src, dst, cv::Size(static_cast<int>(width), static_cast<int>(height)),
                   0.0, 0.0, cv::INTER_AREA);
        if (shouldCancel && shouldCancel()) return nullptr;
        if (!dst.isContinuous()) dst = dst.clone();
        if (dst.isContinuous()) {
            auto result = std::make_shared<DecodedImage>();
            result->width=width; result->height=height;
            result->sourceWidth=source.sourceWidth?source.sourceWidth:source.width;
            result->sourceHeight=source.sourceHeight?source.sourceHeight:source.height;
            result->maximumDecodedEdge=maximumEdge; result->outputWidth=source.outputWidth; result->outputHeight=source.outputHeight;
            result->editPreview=source.editPreview; result->recipeRevision=source.recipeRevision; result->usedEmbeddedIcc=source.usedEmbeddedIcc;
            result->ignoredBrokenIcc=source.ignoredBrokenIcc; result->fromRawPreview=source.fromRawPreview; result->fromPsdPreview=source.fromPsdPreview;
            result->sequenceProxy=source.sequenceProxy; result->displayProxy=true; result->animationSource=source.animationSource;
            result->srgbPixels.assign(dst.data, dst.data + static_cast<std::ptrdiff_t>(bytes64));
            if (produceDisplayPixels) result->displayPixels=result->srgbPixels;
            return result;
        }
    } catch (const cv::Exception&) {
        if (shouldCancel && shouldCancel()) return nullptr;
    } catch (const std::bad_alloc&) {
        if (shouldCancel && shouldCancel()) return nullptr;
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

    auto result = std::make_shared<DecodedImage>();
    result->width = width;
    result->height = height;
    result->sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    result->sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    result->maximumDecodedEdge = maximumEdge;
    result->outputWidth = source.outputWidth;
    result->outputHeight = source.outputHeight;
    result->editPreview = source.editPreview;
    result->recipeRevision = source.recipeRevision;
    result->usedEmbeddedIcc = source.usedEmbeddedIcc;
    result->ignoredBrokenIcc = source.ignoredBrokenIcc;
    result->fromRawPreview = source.fromRawPreview;
    result->fromPsdPreview = source.fromPsdPreview;
    result->sequenceProxy = source.sequenceProxy;
    result->displayProxy = true;
    result->animationSource = source.animationSource;
    result->srgbPixels.resize(static_cast<std::size_t>(bytes64));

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
                    result->srgbPixels[destination + channel] = static_cast<BYTE>(
                        (top * inverseY + bottom * y.weight + kWeightOne / 2u) / kWeightOne);
                }
            }
        }
    };
    ParallelFor(0u, height, 32u, scaleRows, shouldCancel);
    if (cancelled.load() || (shouldCancel && shouldCancel())) return nullptr;
    if (produceDisplayPixels) result->displayPixels = result->srgbPixels;
    return result;
}


}  // namespace fasticc
