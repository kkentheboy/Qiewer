#include "png_perceptual.h"
#include "thread_pool.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace fasticc {
namespace {

struct PixelView {
    int b = 0;
    int g = 0;
    int r = 0;
    int a = 0;
};

std::size_t ExpectedBytes(const DecodedImage& image) noexcept {
    if (image.width == 0u || image.height == 0u) return 0u;
    const std::uint64_t pixels =
        static_cast<std::uint64_t>(image.width) * static_cast<std::uint64_t>(image.height);
    if (pixels > std::numeric_limits<std::size_t>::max() / 4u) return 0u;
    return static_cast<std::size_t>(pixels) * 4u;
}

PixelView ReadPixel(const std::vector<BYTE>& pixels, std::size_t index) noexcept {
    const std::size_t offset = index * 4u;
    return PixelView{
        static_cast<int>(pixels[offset + 0u]),
        static_cast<int>(pixels[offset + 1u]),
        static_cast<int>(pixels[offset + 2u]),
        static_cast<int>(pixels[offset + 3u])};
}

int VisibleLuma(const PixelView& pixel) noexcept {
    // Input is premultiplied BGRA. Using premultiplied luma makes transparent
    // content naturally contribute less to texture/gradient decisions.
    return (18 * pixel.b + 183 * pixel.g + 55 * pixel.r + 128) >> 8;
}

const std::array<std::uint8_t, 65536>& PerceptualUnpremulLut() noexcept {
    static const std::array<std::uint8_t, 65536> lut = [] {
        std::array<std::uint8_t, 65536> values{};
        for (int alpha = 1; alpha < 256; ++alpha) {
            const std::size_t row = static_cast<std::size_t>(alpha) * 256u;
            const int half = alpha / 2;
            for (int value = 0; value < 256; ++value) {
                values[row + static_cast<std::size_t>(value)] = static_cast<std::uint8_t>(
                    std::clamp((value * 255 + half) / alpha, 0, 255));
            }
        }
        return values;
    }();
    return lut;
}

int StraightFromPremultiplied(int value, int alpha) noexcept {
    if (alpha <= 0) return 0;
    if (alpha >= 255) return std::clamp(value, 0, 255);
    return static_cast<int>(
        PerceptualUnpremulLut()[(static_cast<std::size_t>(alpha) << 8u) |
                                static_cast<std::size_t>(std::clamp(value, 0, 255))]);
}

BYTE Premultiply(int value, int alpha) noexcept {
    value = std::clamp(value, 0, 255);
    alpha = std::clamp(alpha, 0, 255);
    return static_cast<BYTE>((value * alpha + 127) / 255);
}

double Quantize(double value, double step, double dither) noexcept {
    if (step <= 1.0001) return std::clamp(value, 0.0, 255.0);
    const double shifted = std::clamp(value + dither, 0.0, 255.0);
    return std::clamp(std::round(shifted / step) * step, 0.0, 255.0);
}

int BaseStepForQuality(int quality) noexcept {
    quality = std::clamp(quality, 1, 100);
    if (quality >= 98) return 1;
    const double loss = static_cast<double>(100 - quality) / 100.0;
    // Continuous quality->error mapping. Around Q90 the base RGB grid is about
    // three code values (roughly 6-7 effective bits), while lower qualities
    // grow progressively instead of snapping to fixed channel bit depths.
    const double step = 1.0 + 20.0 * std::pow(loss, 1.05);
    return std::clamp(static_cast<int>(std::ceil(step)), 2, 24);
}

int NeighborGradient(
    const std::vector<BYTE>& pixels,
    const std::vector<std::uint8_t>& lumaPlane,
    UINT width,
    UINT height,
    UINT x,
    UINT y,
    int currentLuma,
    int currentAlpha,
    int& alphaGradient) noexcept {
    int gradient = 0;
    alphaGradient = 0;
    const auto consider = [&](UINT nx, UINT ny) {
        const std::size_t nIdx = static_cast<std::size_t>(ny) * width + nx;
        gradient = std::max(gradient, std::abs(static_cast<int>(lumaPlane[nIdx]) - currentLuma));
        alphaGradient = std::max(alphaGradient, std::abs(static_cast<int>(pixels[nIdx * 4u + 3u]) - currentAlpha));
    };
    if (x > 0u) consider(x - 1u, y);
    if (x + 1u < width) consider(x + 1u, y);
    if (y > 0u) consider(x, y - 1u);
    if (y + 1u < height) consider(x, y + 1u);
    return gradient;
}

void CopyImageSemantics(const DecodedImage& source, DecodedImage& output) {
    output = DecodedImage{};
    output.width = source.width;
    output.height = source.height;
    output.sourceWidth = source.width;
    output.sourceHeight = source.height;
    output.outputWidth = source.outputWidth;
    output.outputHeight = source.outputHeight;
    output.editPreview = source.editPreview;
    output.recipeRevision = source.recipeRevision;
    output.usedEmbeddedIcc = source.usedEmbeddedIcc;
    output.ignoredBrokenIcc = source.ignoredBrokenIcc;
    output.fromRawPreview = false;
    output.fromPsdPreview = false;
    // Compression candidates are single-frame sRGB storage rasters. Copy only
    // that plane; duplicating monitor/display pixels here can add hundreds of MiB
    // of pointless peak memory on large PNGs.
    output.srgbPixels = source.srgbPixels;
}

} // namespace

bool ApplyPngPerceptualQuantization(
    const DecodedImage& source,
    int quality,
    DecodedImage& output,
    PngPerceptualStats* stats) noexcept {
    PngPerceptualStats localStats;
    localStats.quality = std::clamp(quality, 1, 100);
    try {
        const std::size_t expected = ExpectedBytes(source);
        if (expected == 0u || source.srgbPixels.size() < expected) return false;
        CopyImageSemantics(source, output);
        if (output.srgbPixels.size() > expected) output.srgbPixels.resize(expected);

        const std::size_t pixelCount = expected / 4u;
        std::uint64_t transparentCount = 0u;
        std::uint64_t opaqueCount = 0u;
        std::uint64_t semiCount = 0u;
        std::uint64_t smoothEdges = 0u;
        std::uint64_t texturedEdges = 0u;
        std::uint64_t measuredEdges = 0u;
        std::array<bool, 4096> coarseColors{};
        std::size_t coarseColorCount = 0u;
        const std::size_t sampleStride = std::max<std::size_t>(1u, pixelCount / 500000u);

        for (std::size_t index = 0u; index < pixelCount; index += sampleStride) {
            const PixelView pixel = ReadPixel(source.srgbPixels, index);
            if (pixel.a == 0) ++transparentCount;
            else if (pixel.a == 255) ++opaqueCount;
            else ++semiCount;

            if (pixel.a > 0) {
                const int r = StraightFromPremultiplied(pixel.r, pixel.a);
                const int g = StraightFromPremultiplied(pixel.g, pixel.a);
                const int b = StraightFromPremultiplied(pixel.b, pixel.a);
                const std::size_t bucket =
                    (static_cast<std::size_t>(r >> 4) << 8u) |
                    (static_cast<std::size_t>(g >> 4) << 4u) |
                    static_cast<std::size_t>(b >> 4);
                if (!coarseColors[bucket]) {
                    coarseColors[bucket] = true;
                    ++coarseColorCount;
                }
            }

            const UINT x = static_cast<UINT>(index % source.width);
            const UINT y = static_cast<UINT>(index / source.width);
            const int luma = VisibleLuma(pixel);
            if (x + 1u < source.width) {
                const PixelView right = ReadPixel(source.srgbPixels, index + 1u);
                const int delta = std::abs(VisibleLuma(right) - luma);
                if (delta >= 2 && delta <= 14) ++smoothEdges;
                if (delta >= 32) ++texturedEdges;
                ++measuredEdges;
            }
            if (y + 1u < source.height) {
                const PixelView down = ReadPixel(source.srgbPixels, index + source.width);
                const int delta = std::abs(VisibleLuma(down) - luma);
                if (delta >= 2 && delta <= 14) ++smoothEdges;
                if (delta >= 32) ++texturedEdges;
                ++measuredEdges;
            }
        }

        const std::uint64_t alphaSamples = transparentCount + opaqueCount + semiCount;
        if (semiCount == 0u) {
            localStats.alphaKind = transparentCount == 0u
                ? PngAlphaKind::Opaque : PngAlphaKind::Binary;
        } else {
            const double semiRatio = alphaSamples == 0u ? 0.0
                : static_cast<double>(semiCount) / static_cast<double>(alphaSamples);
            localStats.alphaKind = semiRatio <= 0.08
                ? PngAlphaKind::SparseSemiTransparent
                : PngAlphaKind::ExtensiveSemiTransparent;
        }
        const double smoothRatio = measuredEdges == 0u ? 0.0
            : static_cast<double>(smoothEdges) / static_cast<double>(measuredEdges);
        const double textureRatio = measuredEdges == 0u ? 0.0
            : static_cast<double>(texturedEdges) / static_cast<double>(measuredEdges);
        localStats.smoothGradientRisk = smoothRatio >= 0.18 && textureRatio < 0.18;
        localStats.highTexture = textureRatio >= 0.20;
        localStats.simpleColorImage = coarseColorCount <= 96u &&
            localStats.alphaKind != PngAlphaKind::ExtensiveSemiTransparent;

        if (localStats.quality == 100) {
            localStats.baseLumaStep = 1;
            localStats.baseChromaStep = 1;
            localStats.changed = false;
            if (stats) *stats = localStats;
            return true;
        }

        const int baseStep = BaseStepForQuality(localStats.quality);
        localStats.baseLumaStep = baseStep;
        // Keep one RGB lattice at the base quality. Content/alpha weighting may
        // move texture or visually weak transparent interiors to a coarser
        // multiple of this grid, which is friendlier to PNG predictors than
        // converting a quantized YCbCr lattice back into irregular RGB values.
        localStats.baseChromaStep = baseStep;

        static constexpr int kBayer4x4[16] = {
             0,  8,  2, 10,
            12,  4, 14,  6,
             3, 11,  1,  9,
            15,  7, 13,  5};

        std::vector<std::uint8_t> lumaPlane(pixelCount);
        const std::size_t rowsPerSlice = std::max<std::size_t>(
            (static_cast<std::size_t>(source.height) + 15u) / 16u,
            (65536u + std::max<UINT>(source.width, 1u) - 1u) / std::max<UINT>(source.width, 1u));
        ParallelFor(0u, source.height, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                for (UINT x = 0u; x < source.width; ++x) {
                    const std::size_t idx = y * source.width + x;
                    lumaPlane[idx] = static_cast<std::uint8_t>(
                        VisibleLuma(ReadPixel(source.srgbPixels, idx)));
                }
            }
        });

        const auto& unpremulLut = PerceptualUnpremulLut();
        std::atomic_bool changed{false};
        ParallelFor(0u, source.height, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
            bool localChanged = false;
            for (std::size_t row = firstRow; row < lastRow; ++row) {
                const UINT y = static_cast<UINT>(row);
                for (UINT x = 0u; x < source.width; ++x) {
                    const std::size_t index = row * source.width + x;
                    const std::size_t offset = index * 4u;
                    const PixelView pixel = ReadPixel(source.srgbPixels, index);
                    if (pixel.a == 0) {
                        if (output.srgbPixels[offset + 0u] != 0u ||
                            output.srgbPixels[offset + 1u] != 0u ||
                            output.srgbPixels[offset + 2u] != 0u) localChanged = true;
                        output.srgbPixels[offset + 0u] = 0u;
                        output.srgbPixels[offset + 1u] = 0u;
                        output.srgbPixels[offset + 2u] = 0u;
                        output.srgbPixels[offset + 3u] = 0u;
                        continue;
                    }

                    const std::size_t alphaRow = static_cast<std::size_t>(pixel.a) << 8u;
                    const int straightR = pixel.a >= 255 ? pixel.r : unpremulLut[alphaRow | pixel.r];
                    const int straightG = pixel.a >= 255 ? pixel.g : unpremulLut[alphaRow | pixel.g];
                    const int straightB = pixel.a >= 255 ? pixel.b : unpremulLut[alphaRow | pixel.b];
                    const int luma = static_cast<int>(lumaPlane[index]);
                    int alphaGradient = 0;
                    const int gradient = NeighborGradient(
                        source.srgbPixels, lumaPlane, source.width, source.height, x, y,
                        luma, pixel.a, alphaGradient);

                    int channelStep = localStats.baseLumaStep;
                    if (gradient >= 40) {
                        channelStep = std::min(64, channelStep * 2);
                    }
                    if (pixel.a < 96 && alphaGradient < 12) {
                        channelStep = std::min(64, localStats.baseLumaStep *
                            (pixel.a < 32 ? 3 : 2));
                    }
                    if (alphaGradient >= 12) channelStep = localStats.baseLumaStep;

                    double dither = 0.0;
                    const bool smoothLocal = gradient >= 1 && gradient <= 5;
                    if (smoothLocal && alphaGradient <= 2 && localStats.smoothGradientRisk &&
                        localStats.quality <= 70 && channelStep >= 6) {
                        const int matrix = kBayer4x4[(y & 3u) * 4u + (x & 3u)];
                        const double centered = (static_cast<double>(matrix) - 7.5) / 7.5;
                        dither = centered * static_cast<double>(channelStep) * 0.10;
                    }

                    const int quantR = std::clamp(static_cast<int>(std::lround(
                        Quantize(straightR, channelStep, dither * 0.6))), 0, 255);
                    const int quantG = std::clamp(static_cast<int>(std::lround(
                        Quantize(straightG, channelStep, dither))), 0, 255);
                    const int quantB = std::clamp(static_cast<int>(std::lround(
                        Quantize(straightB, channelStep, dither * 0.6))), 0, 255);

                    const BYTE outB = Premultiply(quantB, pixel.a);
                    const BYTE outG = Premultiply(quantG, pixel.a);
                    const BYTE outR = Premultiply(quantR, pixel.a);
                    if (outB != output.srgbPixels[offset + 0u] ||
                        outG != output.srgbPixels[offset + 1u] ||
                        outR != output.srgbPixels[offset + 2u]) localChanged = true;
                    output.srgbPixels[offset + 0u] = outB;
                    output.srgbPixels[offset + 1u] = outG;
                    output.srgbPixels[offset + 2u] = outR;
                    // Alpha stays byte-exact at every lossy quality.
                    output.srgbPixels[offset + 3u] = static_cast<BYTE>(pixel.a);
                }
            }
            if (localChanged) changed.store(true, std::memory_order_relaxed);
        });

        localStats.changed = changed.load(std::memory_order_relaxed);
        if (stats) *stats = localStats;
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace fasticc
