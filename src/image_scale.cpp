#include "image_scale.h"
#include "thread_pool.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace fasticc {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kLanczosRadius = 3;

bool Cancelled(const std::function<bool()>& shouldCancel) {
    return shouldCancel && shouldCancel();
}

float Sinc(float value) {
    if (std::abs(value) < 1.0e-6f) return 1.0f;
    const float x = kPi * value;
    return std::sin(x) / x;
}

float Lanczos(float value) {
    value = std::abs(value);
    if (value >= static_cast<float>(kLanczosRadius)) return 0.0f;
    return Sinc(value) * Sinc(value / static_cast<float>(kLanczosRadius));
}

struct Weight {
    int index = 0;
    float value = 0.0f;
};

using WeightList = std::array<Weight, kLanczosRadius * 2>;

std::vector<WeightList> BuildWeights(
    unsigned int sourceSize,
    unsigned int targetSize,
    const std::function<bool()>& shouldCancel) {
    std::vector<WeightList> table(targetSize);
    if (sourceSize == 0 || targetSize == 0) return table;
    const float scale = static_cast<float>(targetSize) / static_cast<float>(sourceSize);
    for (unsigned int destination = 0; destination < targetSize; ++destination) {
        if ((destination & 1023u) == 0u && Cancelled(shouldCancel)) return {};
        const float sourceCenter =
            (static_cast<float>(destination) + 0.5f) / scale - 0.5f;
        const int first = static_cast<int>(std::floor(sourceCenter)) - kLanczosRadius + 1;
        float sum = 0.0f;
        for (int tap = 0; tap < kLanczosRadius * 2; ++tap) {
            const int rawIndex = first + tap;
            const int clampedIndex = std::clamp(rawIndex, 0, static_cast<int>(sourceSize) - 1);
            const float value = Lanczos(sourceCenter - static_cast<float>(rawIndex));
            table[destination][static_cast<std::size_t>(tap)] = {clampedIndex, value};
            sum += value;
        }
        if (std::abs(sum) < 1.0e-8f) {
            table[destination][kLanczosRadius - 1] = {
                std::clamp(static_cast<int>(std::lround(sourceCenter)),
                    0, static_cast<int>(sourceSize) - 1),
                1.0f};
            sum = 1.0f;
        }
        for (Weight& weight : table[destination]) weight.value /= sum;
    }
    return table;
}

BYTE ClampByte(float value) {
    return static_cast<BYTE>(std::clamp(std::lround(value), 0l, 255l));
}

const std::array<float, 256>& ReciprocalAlphaLut() {
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> values{};
        values[0] = 0.0f;
        for (std::size_t alpha = 1; alpha < values.size(); ++alpha) {
            values[alpha] = 255.0f / static_cast<float>(alpha);
        }
        return values;
    }();
    return lut;
}

float StraightChannel(const std::vector<BYTE>& pixels, std::size_t offset, int channel) {
    const BYTE alpha = pixels[offset + 3u];
    if (alpha == 0u) return 0.0f;
    const BYTE value = pixels[offset + static_cast<std::size_t>(channel)];
    if (alpha == 255u) return static_cast<float>(value);
    return std::min(255.0f, static_cast<float>(value) * ReciprocalAlphaLut()[alpha]);
}

bool Resample(
    const std::vector<BYTE>& source,
    unsigned int sourceWidth,
    unsigned int sourceHeight,
    unsigned int targetWidth,
    unsigned int targetHeight,
    std::vector<BYTE>& output,
    const std::function<bool()>& shouldCancel) {
    const std::size_t sourceBytes =
        static_cast<std::size_t>(sourceWidth) * sourceHeight * 4u;
    if (sourceWidth == 0 || sourceHeight == 0 || source.size() < sourceBytes) return false;

    const std::size_t horizontalBytes =
        static_cast<std::size_t>(targetWidth) * sourceHeight * 4u;
    const std::size_t targetBytes =
        static_cast<std::size_t>(targetWidth) * targetHeight * 4u;

    std::vector<BYTE> horizontal(horizontalBytes);
    output.resize(targetBytes);
    const auto horizontalWeights = BuildWeights(sourceWidth, targetWidth, shouldCancel);
    if (horizontalWeights.size() != targetWidth) return false;
    const auto verticalWeights = BuildWeights(sourceHeight, targetHeight, shouldCancel);
    if (verticalWeights.size() != targetHeight) return false;

    std::atomic_bool cancelled{false};
    const auto horizontalPass = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row & 15u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true);
                return;
            }
            const unsigned int y = static_cast<unsigned int>(row);
            for (unsigned int x = 0; x < targetWidth; ++x) {
                float channels[4]{};
                for (const Weight& weight : horizontalWeights[x]) {
                    const std::size_t offset =
                        (static_cast<std::size_t>(y) * sourceWidth +
                         static_cast<unsigned int>(weight.index)) * 4u;
                    for (int channel = 0; channel < 4; ++channel) {
                        channels[channel] +=
                            static_cast<float>(source[offset + static_cast<std::size_t>(channel)]) *
                            weight.value;
                    }
                }
                const std::size_t destination =
                    (static_cast<std::size_t>(y) * targetWidth + x) * 4u;
                for (int channel = 0; channel < 4; ++channel) {
                    horizontal[destination + static_cast<std::size_t>(channel)] = ClampByte(channels[channel]);
                }
            }
        }
    };
    fasticc::ParallelFor(0u, sourceHeight, 24u, horizontalPass, shouldCancel);
    if (cancelled.load() || Cancelled(shouldCancel)) return false;

    const auto verticalPass = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row & 15u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true);
                return;
            }
            const unsigned int y = static_cast<unsigned int>(row);
            for (unsigned int x = 0; x < targetWidth; ++x) {
                float channels[4]{};
                for (const Weight& weight : verticalWeights[y]) {
                    const std::size_t offset =
                        (static_cast<std::size_t>(weight.index) * targetWidth + x) * 4u;
                    for (int channel = 0; channel < 4; ++channel) {
                        channels[channel] +=
                            static_cast<float>(horizontal[offset + static_cast<std::size_t>(channel)]) *
                            weight.value;
                    }
                }
                const std::size_t destination =
                    (static_cast<std::size_t>(y) * targetWidth + x) * 4u;
                const BYTE alpha = ClampByte(channels[3]);
                output[destination + 3u] = alpha;
                for (int channel = 0; channel < 3; ++channel) {
                    output[destination + static_cast<std::size_t>(channel)] =
                        std::min(alpha, ClampByte(channels[channel]));
                }
            }
        }
    };
    fasticc::ParallelFor(0u, targetHeight, 24u, verticalPass, shouldCancel);
    return !cancelled.load() && !Cancelled(shouldCancel);
}

bool ApplyLightDeringAndSharpen(
    std::vector<BYTE>& pixels,
    unsigned int width,
    unsigned int height,
    const ImageScaleOptions& options,
    const std::function<bool()>& shouldCancel) {
    if (pixels.empty() || width == 0 || height == 0) return false;

    // One compact three-channel horizontal blur replaces the previous five
    // full-size float RGB images. This keeps large crop-scale jobs from carrying
    // several additional float image planes while preserving the same filter.
    std::vector<BYTE> horizontal(static_cast<std::size_t>(width) * height * 3u);
    constexpr float weights[3] = {0.25f, 0.50f, 0.25f};
    std::atomic_bool cancelled{false};
    const auto horizontalBlur = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row & 15u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true);
                return;
            }
            const unsigned int y = static_cast<unsigned int>(row);
            for (unsigned int x = 0; x < width; ++x) {
                const std::size_t destination =
                    (static_cast<std::size_t>(y) * width + x) * 3u;
                for (int channel = 0; channel < 3; ++channel) {
                    float value = 0.0f;
                    for (int tap = -1; tap <= 1; ++tap) {
                        const unsigned int sampleX = static_cast<unsigned int>(
                            std::clamp(static_cast<int>(x) + tap, 0, static_cast<int>(width) - 1));
                        const std::size_t sourceOffset =
                            (static_cast<std::size_t>(y) * width + sampleX) * 4u;
                        value += StraightChannel(pixels, sourceOffset, channel) * weights[tap + 1];
                    }
                    horizontal[destination + static_cast<std::size_t>(channel)] = ClampByte(value);
                }
            }
        }
    };
    fasticc::ParallelFor(0u, height, 24u, horizontalBlur, shouldCancel);
    if (cancelled.load() || Cancelled(shouldCancel)) return false;

    const float deringMix = options.lightDering ? 0.08f : 0.0f;
    const float amount = std::clamp(options.sharpenAmount, 0.0f, 2.0f);
    const float threshold = static_cast<float>(std::max(0, options.sharpenThreshold));
    const auto verticalSharpen = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row & 15u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true);
                return;
            }
            const unsigned int y = static_cast<unsigned int>(row);
            for (unsigned int x = 0; x < width; ++x) {
                const std::size_t pixelOffset =
                    (static_cast<std::size_t>(y) * width + x) * 4u;
                const BYTE alphaByte = pixels[pixelOffset + 3u];
                const float alpha = static_cast<float>(alphaByte) / 255.0f;
                for (int channel = 0; channel < 3; ++channel) {
                    float blurred = 0.0f;
                    for (int tap = -1; tap <= 1; ++tap) {
                        const unsigned int sampleY = static_cast<unsigned int>(
                            std::clamp(static_cast<int>(y) + tap, 0, static_cast<int>(height) - 1));
                        const std::size_t blurOffset =
                            (static_cast<std::size_t>(sampleY) * width + x) * 3u;
                        blurred += static_cast<float>(
                            horizontal[blurOffset + static_cast<std::size_t>(channel)]) * weights[tap + 1];
                    }
                    const float original = StraightChannel(pixels, pixelOffset, channel);
                    const float base = original * (1.0f - deringMix) + blurred * deringMix;
                    const float detail = base - blurred;
                    const float sharpened =
                        std::abs(detail) >= threshold ? base + detail * amount : base;
                    pixels[pixelOffset + static_cast<std::size_t>(channel)] = alphaByte == 255u
                        ? ClampByte(std::clamp(sharpened, 0.0f, 255.0f))
                        : std::min(alphaByte, ClampByte(std::clamp(sharpened, 0.0f, 255.0f) * alpha));
                }
            }
        }
    };
    fasticc::ParallelFor(0u, height, 24u, verticalSharpen, shouldCancel);
    return !cancelled.load() && !Cancelled(shouldCancel);
}

bool ScalePixels(
    const std::vector<BYTE>& source,
    unsigned int width,
    unsigned int height,
    unsigned int targetWidth,
    unsigned int targetHeight,
    std::vector<BYTE>& output,
    const ImageScaleOptions& options,
    const std::function<bool()>& shouldCancel) {
    if (!Resample(source, width, height, targetWidth, targetHeight, output, shouldCancel)) return false;
    // Enlargement benefits from the existing light de-ring/sharpen stage.  Do
    // not sharpen a no-op or future downscale path.
    if (targetWidth <= width && targetHeight <= height) return true;
    return ApplyLightDeringAndSharpen(output, targetWidth, targetHeight, options, shouldCancel);
}

}  // namespace

namespace {

bool ResolveScaledDimensions(
    unsigned int width, unsigned int height, double scaleFactor,
    const ImageScaleOptions& options, unsigned int& targetWidth,
    unsigned int& targetHeight) noexcept {
    targetWidth = 0u;
    targetHeight = 0u;
    if (width == 0u || height == 0u || !std::isfinite(scaleFactor) || scaleFactor <= 0.0) return false;
    const long double scaledWidth = static_cast<long double>(width) * scaleFactor;
    const long double scaledHeight = static_cast<long double>(height) * scaleFactor;
    if (scaledWidth < 1.0L || scaledHeight < 1.0L ||
        scaledWidth > static_cast<long double>(options.maximumDimension) ||
        scaledHeight > static_cast<long double>(options.maximumDimension)) return false;
    const auto roundedWidth = static_cast<std::uint64_t>(std::llround(scaledWidth));
    const auto roundedHeight = static_cast<std::uint64_t>(std::llround(scaledHeight));
    if (roundedWidth == 0u || roundedHeight == 0u ||
        roundedWidth > options.maximumDimension || roundedHeight > options.maximumDimension) return false;
    const std::uint64_t outputPixels = roundedWidth * roundedHeight;
    if (outputPixels > static_cast<std::uint64_t>(options.maximumOutputPixels) ||
        outputPixels > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max() / 4u)) return false;
    targetWidth = static_cast<unsigned int>(roundedWidth);
    targetHeight = static_cast<unsigned int>(roundedHeight);
    return true;
}

}  // namespace

bool CanScaleImage(
    unsigned int width,
    unsigned int height,
    double scaleFactor,
    const ImageScaleOptions& options) noexcept {
    unsigned int targetWidth = 0u;
    unsigned int targetHeight = 0u;
    return ResolveScaledDimensions(width, height, scaleFactor, options, targetWidth, targetHeight);
}

bool CanScaleImage(
    const DecodedImage& source,
    double scaleFactor,
    const ImageScaleOptions& options) {
    if (source.IsAnimated() || !CanScaleImage(source.width, source.height, scaleFactor, options)) return false;
    const std::uint64_t required = static_cast<std::uint64_t>(source.width) * source.height * 4u;
    return static_cast<std::uint64_t>(source.srgbPixels.size()) >= required ||
        static_cast<std::uint64_t>(source.displayPixels.size()) >= required;
}

std::shared_ptr<DecodedImage> ScaleImage(
    const DecodedImage& source,
    double scaleFactor,
    const ImageScaleOptions& options,
    std::wstring* errorMessage,
    const std::function<bool()>& shouldCancel) {
    if (errorMessage) errorMessage->clear();
    if (Cancelled(shouldCancel)) {
        if (errorMessage) *errorMessage = L"操作已取消。";
        return nullptr;
    }
    unsigned int targetWidth = 0u;
    unsigned int targetHeight = 0u;
    if (!ResolveScaledDimensions(source.width, source.height, scaleFactor, options, targetWidth, targetHeight) ||
        !CanScaleImage(source, scaleFactor, options)) {
        if (errorMessage) *errorMessage = L"缩放后的图片超过安全尺寸或内存限制。";
        return nullptr;
    }
    if (targetWidth == source.width && targetHeight == source.height) {
        auto copy = std::make_shared<DecodedImage>(source);
        if (!options.produceDisplayPixels) copy->displayPixels.clear();
        return copy;
    }

    const auto& sourcePixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    auto output = std::make_shared<DecodedImage>();
    output->width = targetWidth;
    output->height = targetHeight;
    output->sourceWidth = targetWidth;
    output->sourceHeight = targetHeight;
    output->outputWidth = targetWidth;
    output->outputHeight = targetHeight;
    output->usedEmbeddedIcc = source.usedEmbeddedIcc;
    output->ignoredBrokenIcc = source.ignoredBrokenIcc;
    output->fromRawPreview = source.fromRawPreview;
    output->fromPsdPreview = source.fromPsdPreview;

    if (!ScalePixels(sourcePixels, source.width, source.height, targetWidth, targetHeight,
            output->srgbPixels, options, shouldCancel)) {
        if (errorMessage) {
            *errorMessage = Cancelled(shouldCancel) ? L"操作已取消。" : L"无法缩放图片像素。";
        }
        return nullptr;
    }
    if (options.produceDisplayPixels) output->displayPixels = output->srgbPixels;
    else output->displayPixels.clear();
    return output;
}

}  // namespace fasticc
