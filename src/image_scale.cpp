#include "image_scale.h"
#include "image_scale_internal.h"
#include "thread_pool.h"

#include <emmintrin.h>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))
#include <intrin.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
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

struct WeightTable {
    unsigned int targetSize = 0u;
    std::vector<std::uint32_t> rowStart;
    std::vector<int> indices;
    std::vector<float> weights;
};

WeightTable BuildWeights(
    unsigned int sourceSize,
    unsigned int targetSize,
    const std::function<bool()>& shouldCancel) {
    WeightTable table;
    if (sourceSize == 0u || targetSize == 0u) return table;
    const float scale = static_cast<float>(targetSize) / static_cast<float>(sourceSize);
    const float filterScale = scale < 1.0f ? scale : 1.0f;
    const float supportRadius = scale < 1.0f
        ? std::min(64.0f, static_cast<float>(kLanczosRadius) / std::max(filterScale, 0.02f))
        : static_cast<float>(kLanczosRadius);
    const int radiusCeil = std::max(kLanczosRadius, static_cast<int>(std::ceil(supportRadius)));
    const int tapsPerDest = radiusCeil * 2;

    table.targetSize = targetSize;
    table.rowStart.resize(static_cast<std::size_t>(targetSize) + 1u);
    table.indices.reserve(static_cast<std::size_t>(targetSize) * static_cast<std::size_t>(tapsPerDest));
    table.weights.reserve(static_cast<std::size_t>(targetSize) * static_cast<std::size_t>(tapsPerDest));

    for (unsigned int destination = 0u; destination < targetSize; ++destination) {
        if ((destination & 1023u) == 0u && Cancelled(shouldCancel)) return {};
        table.rowStart[destination] = static_cast<std::uint32_t>(table.indices.size());
        const float sourceCenter =
            (static_cast<float>(destination) + 0.5f) / scale - 0.5f;
        const int first = static_cast<int>(std::floor(sourceCenter)) - radiusCeil + 1;
        const std::size_t tapBase = table.weights.size();
        float sum = 0.0f;
        for (int tap = 0; tap < tapsPerDest; ++tap) {
            const int rawIndex = first + tap;
            const int clampedIndex = std::clamp(rawIndex, 0, static_cast<int>(sourceSize) - 1);
            const float value = Lanczos((sourceCenter - static_cast<float>(rawIndex)) * filterScale);
            table.indices.push_back(clampedIndex);
            table.weights.push_back(value);
            sum += value;
        }
        if (std::abs(sum) < 1.0e-8f) {
            const std::size_t mid = tapBase + static_cast<std::size_t>(radiusCeil - 1);
            table.indices[mid] = std::clamp(
                static_cast<int>(std::lround(sourceCenter)),
                0,
                static_cast<int>(sourceSize) - 1);
            table.weights[mid] = 1.0f;
            sum = 1.0f;
        }
        const float invSum = 1.0f / sum;
        for (std::size_t i = tapBase; i < table.weights.size(); ++i) {
            table.weights[i] *= invSum;
        }
    }
    table.rowStart[targetSize] = static_cast<std::uint32_t>(table.indices.size());
    return table;
}

BYTE ClampByte(float value) {
    return static_cast<BYTE>(std::clamp(std::lround(value), 0l, 255l));
}

bool DetectAvx2FmaSupport() noexcept {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))
    int info0[4]{};
    __cpuid(info0, 0);
    if (info0[0] < 7) return false;
    int info1[4]{};
    __cpuid(info1, 1);
    const bool hasOsxsave = (info1[2] & (1 << 27)) != 0;
    const bool hasAvx = (info1[2] & (1 << 28)) != 0;
    const bool hasFma = (info1[2] & (1 << 12)) != 0;
    if (!hasOsxsave || !hasAvx || !hasFma) return false;
    const unsigned long long xcr0 = _xgetbv(0);
    if ((xcr0 & 0x6ull) != 0x6ull) return false;
    int info7[4]{};
    __cpuidex(info7, 7, 0);
    return (info7[1] & (1 << 5)) != 0;
#else
    return false;
#endif
}

bool SupportsAvx2Fma() noexcept {
    static const bool supported = DetectAvx2FmaSupport();
    return supported;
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
    if (sourceWidth == 0u || sourceHeight == 0u || targetWidth == 0u || targetHeight == 0u) return false;
    const std::uint64_t sourcePixels = static_cast<std::uint64_t>(sourceWidth) * sourceHeight;
    const std::uint64_t horizPixels = static_cast<std::uint64_t>(targetWidth) * sourceHeight;
    const std::uint64_t targetPixels = static_cast<std::uint64_t>(targetWidth) * targetHeight;
    if (sourcePixels > std::numeric_limits<std::size_t>::max() / 4u ||
        horizPixels > std::numeric_limits<std::size_t>::max() / (4u * sizeof(float)) ||
        targetPixels > std::numeric_limits<std::size_t>::max() / 4u) {
        return false;
    }
    const std::size_t sourceBytes = static_cast<std::size_t>(sourcePixels) * 4u;
    if (source.size() < sourceBytes) return false;

    const std::size_t horizontalFloats = static_cast<std::size_t>(horizPixels) * 4u;
    const std::size_t targetBytes = static_cast<std::size_t>(targetPixels) * 4u;

    std::vector<float> horizontal(horizontalFloats);
    output.resize(targetBytes);
    const WeightTable horizontalWeights = BuildWeights(sourceWidth, targetWidth, shouldCancel);
    if (horizontalWeights.targetSize != targetWidth) return false;
    const WeightTable verticalWeights = BuildWeights(sourceHeight, targetHeight, shouldCancel);
    if (verticalWeights.targetSize != targetHeight) return false;

    const bool useAvx2 = SupportsAvx2Fma();
    std::atomic_bool cancelled{false};
    const auto horizontalPass = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row & 15u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const BYTE* srcRow = source.data() + row * sourceWidth * 4u;
            float* dstRow = horizontal.data() + row * targetWidth * 4u;
            if (useAvx2) {
                detail::ResampleHorizontalRowAvx2(
                    srcRow,
                    horizontalWeights.indices.data(),
                    horizontalWeights.weights.data(),
                    horizontalWeights.rowStart.data(),
                    targetWidth,
                    dstRow);
            } else {
                detail::ResampleHorizontalRowSse2(
                    srcRow,
                    horizontalWeights.indices.data(),
                    horizontalWeights.weights.data(),
                    horizontalWeights.rowStart.data(),
                    targetWidth,
                    dstRow);
            }
        }
    };
    fasticc::ParallelFor(0u, sourceHeight, 24u, horizontalPass, shouldCancel);
    if (cancelled.load(std::memory_order_relaxed) || Cancelled(shouldCancel)) return false;

    const auto verticalPass = [&](std::size_t firstRow, std::size_t lastRow) {
        std::vector<float> rowAccum(static_cast<std::size_t>(targetWidth) * 4u);
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row & 15u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::uint32_t tapBegin = verticalWeights.rowStart[row];
            const std::uint32_t tapEnd = verticalWeights.rowStart[row + 1u];
            BYTE* outRow = output.data() + row * targetWidth * 4u;
            if (useAvx2) {
                detail::ResampleVerticalRowAvx2(
                    horizontal.data(),
                    targetWidth,
                    verticalWeights.indices.data(),
                    verticalWeights.weights.data(),
                    tapBegin,
                    tapEnd,
                    rowAccum.data(),
                    outRow);
            } else {
                detail::ResampleVerticalRowSse2(
                    horizontal.data(),
                    targetWidth,
                    verticalWeights.indices.data(),
                    verticalWeights.weights.data(),
                    tapBegin,
                    tapEnd,
                    rowAccum.data(),
                    outRow);
            }
        }
    };
    fasticc::ParallelFor(0u, targetHeight, 24u, verticalPass, shouldCancel);
    return !cancelled.load(std::memory_order_relaxed) && !Cancelled(shouldCancel);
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

namespace detail {

void ResampleHorizontalRowSse2(
    const unsigned char* srcRow,
    const int* tapIndices,
    const float* tapWeights,
    const std::uint32_t* rowStart,
    unsigned int targetWidth,
    float* dstRow) noexcept {
    const __m128i zeroi = _mm_setzero_si128();
    const __m128 zero = _mm_setzero_ps();
    const __m128 max255 = _mm_set1_ps(255.0f);
    for (unsigned int x = 0u; x < targetWidth; ++x) {
        const std::uint32_t begin = rowStart[x];
        const std::uint32_t end = rowStart[x + 1u];
        __m128 acc = _mm_setzero_ps();
        for (std::uint32_t k = begin; k < end; ++k) {
            std::uint32_t px = 0u;
            std::memcpy(&px, srcRow + static_cast<std::size_t>(tapIndices[k]) * 4u, 4u);
            const __m128i u8 = _mm_cvtsi32_si128(static_cast<int>(px));
            const __m128i u16 = _mm_unpacklo_epi8(u8, zeroi);
            const __m128i u32 = _mm_unpacklo_epi16(u16, zeroi);
            const __m128 f = _mm_cvtepi32_ps(u32);
            acc = _mm_add_ps(acc, _mm_mul_ps(f, _mm_set1_ps(tapWeights[k])));
        }
        acc = _mm_min_ps(max255, _mm_max_ps(zero, acc));
        _mm_storeu_ps(dstRow + static_cast<std::size_t>(x) * 4u, acc);
    }
}

void ResampleVerticalRowSse2(
    const float* horizontal,
    unsigned int targetWidth,
    const int* tapIndices,
    const float* tapWeights,
    std::uint32_t tapBegin,
    std::uint32_t tapEnd,
    float* rowAccum,
    unsigned char* outRow) noexcept {
    const std::size_t floatCount = static_cast<std::size_t>(targetWidth) * 4u;
    std::memset(rowAccum, 0, floatCount * sizeof(float));

    const std::size_t strideFloats = floatCount;
    for (std::uint32_t k = tapBegin; k < tapEnd; ++k) {
        const __m128 vw = _mm_set1_ps(tapWeights[k]);
        const float* src = horizontal + static_cast<std::size_t>(tapIndices[k]) * strideFloats;
        for (std::size_t j = 0u; j + 4u <= floatCount; j += 4u) {
            const __m128 s = _mm_loadu_ps(src + j);
            const __m128 a = _mm_loadu_ps(rowAccum + j);
            _mm_storeu_ps(rowAccum + j, _mm_add_ps(a, _mm_mul_ps(s, vw)));
        }
    }

    const __m128 zero = _mm_setzero_ps();
    const __m128 max255 = _mm_set1_ps(255.0f);
    for (unsigned int x = 0u; x < targetWidth; ++x) {
        const std::size_t off = static_cast<std::size_t>(x) * 4u;
        __m128 v = _mm_loadu_ps(rowAccum + off);
        v = _mm_min_ps(max255, _mm_max_ps(zero, v));
        alignas(16) int rounded[4]{};
        _mm_store_si128(reinterpret_cast<__m128i*>(rounded), _mm_cvtps_epi32(v));
        const unsigned char alpha = static_cast<unsigned char>(std::clamp(rounded[3], 0, 255));
        const unsigned char b = static_cast<unsigned char>(std::min<int>(alpha, std::clamp(rounded[0], 0, 255)));
        const unsigned char g = static_cast<unsigned char>(std::min<int>(alpha, std::clamp(rounded[1], 0, 255)));
        const unsigned char r = static_cast<unsigned char>(std::min<int>(alpha, std::clamp(rounded[2], 0, 255)));
        outRow[off + 0u] = b;
        outRow[off + 1u] = g;
        outRow[off + 2u] = r;
        outRow[off + 3u] = alpha;
    }
}

}  // namespace detail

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

bool CanScaleImageToDimensions(
    unsigned int targetWidth,
    unsigned int targetHeight,
    const ImageScaleOptions& options) noexcept {
    if (targetWidth == 0u || targetHeight == 0u ||
        targetWidth > options.maximumDimension ||
        targetHeight > options.maximumDimension) {
        return false;
    }
    const std::uint64_t outputPixels =
        static_cast<std::uint64_t>(targetWidth) * static_cast<std::uint64_t>(targetHeight);
    return outputPixels <= static_cast<std::uint64_t>(options.maximumOutputPixels) &&
        outputPixels <= static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max() / 4u);
}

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

std::shared_ptr<DecodedImage> ScaleImageToDimensions(
    const DecodedImage& source,
    unsigned int targetWidth,
    unsigned int targetHeight,
    const ImageScaleOptions& options,
    std::wstring* errorMessage,
    const std::function<bool()>& shouldCancel) {
    if (errorMessage) errorMessage->clear();
    if (Cancelled(shouldCancel)) {
        if (errorMessage) *errorMessage = L"操作已取消。";
        return nullptr;
    }
    if (source.IsAnimated() || source.width == 0u || source.height == 0u ||
        !CanScaleImageToDimensions(targetWidth, targetHeight, options)) {
        if (errorMessage) *errorMessage = L"缩放后的图片超过安全尺寸或内存限制。";
        return nullptr;
    }
    const std::uint64_t required = static_cast<std::uint64_t>(source.width) * source.height * 4u;
    const bool hasSrgb = static_cast<std::uint64_t>(source.srgbPixels.size()) >= required;
    const bool hasDisplay = static_cast<std::uint64_t>(source.displayPixels.size()) >= required;
    if (!hasSrgb && !hasDisplay) {
        if (errorMessage) *errorMessage = L"缩放后的图片超过安全尺寸或内存限制。";
        return nullptr;
    }
    if (targetWidth == source.width && targetHeight == source.height) {
        auto copy = std::make_shared<DecodedImage>(source);
        if (copy->srgbPixels.empty() && hasDisplay) copy->srgbPixels = copy->displayPixels;
        if (!options.produceDisplayPixels) copy->displayPixels.clear();
        else if (copy->displayPixels.empty()) copy->displayPixels = copy->srgbPixels;
        return copy;
    }

    const auto& sourcePixels = hasSrgb ? source.srgbPixels : source.displayPixels;
    auto output = std::make_shared<DecodedImage>();
    output->width = targetWidth;
    output->height = targetHeight;
    output->sourceWidth = targetWidth;
    output->sourceHeight = targetHeight;
    output->outputWidth = targetWidth;
    output->outputHeight = targetHeight;
    output->usedEmbeddedIcc = source.usedEmbeddedIcc;
    output->ignoredBrokenIcc = source.ignoredBrokenIcc;
    output->sourceCmyk = source.sourceCmyk;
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
    return ScaleImageToDimensions(source, targetWidth, targetHeight, options, errorMessage, shouldCancel);
}

}  // namespace fasticc
