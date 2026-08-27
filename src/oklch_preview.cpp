#include "oklch_preview.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace fasticc {
namespace {

const std::array<float, 256>& SrgbToLinearLut() {
    static const std::array<float, 256> table = [] {
        std::array<float, 256> result{};
        for (std::size_t i = 0; i < result.size(); ++i) {
            const float encoded = static_cast<float>(i) / 255.0f;
            result[i] = encoded <= 0.04045f
                ? encoded / 12.92f
                : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
        }
        return result;
    }();
    return table;
}

constexpr std::size_t kTransferLutSteps = 4096u;

const std::array<float, kTransferLutSteps + 1u>& CubeRootLut() {
    static const std::array<float, kTransferLutSteps + 1u> table = [] {
        std::array<float, kTransferLutSteps + 1u> result{};
        for (std::size_t i = 0; i < result.size(); ++i) {
            result[i] = std::cbrt(static_cast<float>(i) / static_cast<float>(kTransferLutSteps));
        }
        return result;
    }();
    return table;
}

const std::array<float, kTransferLutSteps + 1u>& LinearToSrgbLut() {
    static const std::array<float, kTransferLutSteps + 1u> table = [] {
        std::array<float, kTransferLutSteps + 1u> result{};
        for (std::size_t i = 0; i < result.size(); ++i) {
            const float linear = static_cast<float>(i) / static_cast<float>(kTransferLutSteps);
            result[i] = linear <= 0.0031308f
                ? linear * 12.92f
                : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        }
        return result;
    }();
    return table;
}

float SampleTransferLut(
    const std::array<float, kTransferLutSteps + 1u>& table,
    float value) noexcept {
    value = std::clamp(value, 0.0f, 1.0f);
    const float position = value * static_cast<float>(kTransferLutSteps);
    const std::size_t index = std::min<std::size_t>(
        static_cast<std::size_t>(position), kTransferLutSteps - 1u);
    const float fraction = position - static_cast<float>(index);
    return table[index] + (table[index + 1u] - table[index]) * fraction;
}

float FastCubeRoot01(float value) noexcept {
    return SampleTransferLut(CubeRootLut(), value);
}

BYTE LinearToSrgbByte(float linear) noexcept {
    const float encoded = SampleTransferLut(LinearToSrgbLut(), linear);
    return static_cast<BYTE>(std::clamp(
        static_cast<int>(std::lround(encoded * 255.0f)), 0, 255));
}

BYTE Unpremultiply(BYTE channel, BYTE alpha) noexcept {
    if (alpha == 0u) return 0u;
    if (alpha == 255u) return channel;
    const unsigned value = (static_cast<unsigned>(channel) * 255u + alpha / 2u) /
        static_cast<unsigned>(alpha);
    return static_cast<BYTE>(std::min(value, 255u));
}

BYTE Premultiply(BYTE channel, BYTE alpha) noexcept {
    if (alpha == 0u) return 0u;
    if (alpha == 255u) return channel;
    return static_cast<BYTE>((static_cast<unsigned>(channel) * alpha + 127u) / 255u);
}

BYTE OklchNeutralGray(BYTE red, BYTE green, BYTE blue) noexcept {
    const auto& linear = SrgbToLinearLut();
    const float r = linear[red];
    const float g = linear[green];
    const float b = linear[blue];

    const float l = 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b;
    const float m = 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b;
    const float s = 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b;

    const float lRoot = FastCubeRoot01(l);
    const float mRoot = FastCubeRoot01(m);
    const float sRoot = FastCubeRoot01(s);
    const float lightness = std::clamp(
        0.2104542553f * lRoot + 0.7936177850f * mRoot - 0.0040720468f * sRoot,
        0.0f, 1.0f);

    // In OKLCH, C=0 means a=b=0. The inverse OKLab transform then has
    // l'=m'=s'=L, so neutral linear RGB is L^3.
    return LinearToSrgbByte(lightness * lightness * lightness);
}

}  // namespace

bool ConvertPremultipliedBgraToOklchGray(
    const std::vector<BYTE>& source,
    UINT width,
    UINT height,
    std::vector<BYTE>& output) {
    output.clear();
    if (width == 0u || height == 0u) return false;
    if (width > std::numeric_limits<std::size_t>::max() / 4u) return false;
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
    if (height > std::numeric_limits<std::size_t>::max() / rowBytes) return false;
    const std::size_t required = rowBytes * static_cast<std::size_t>(height);
    if (source.size() < required) return false;

    try {
        output.resize(required);
    } catch (...) {
        output.clear();
        return false;
    }

    for (std::size_t offset = 0u; offset < required; offset += 4u) {
        const BYTE alpha = source[offset + 3u];
        if (alpha == 0u) {
            output[offset + 0u] = 0u;
            output[offset + 1u] = 0u;
            output[offset + 2u] = 0u;
            output[offset + 3u] = 0u;
            continue;
        }

        const BYTE blue = Unpremultiply(source[offset + 0u], alpha);
        const BYTE green = Unpremultiply(source[offset + 1u], alpha);
        const BYTE red = Unpremultiply(source[offset + 2u], alpha);
        const BYTE gray = OklchNeutralGray(red, green, blue);
        const BYTE premultiplied = Premultiply(gray, alpha);
        output[offset + 0u] = premultiplied;
        output[offset + 1u] = premultiplied;
        output[offset + 2u] = premultiplied;
        output[offset + 3u] = alpha;
    }
    return true;
}

}  // namespace fasticc
