#include "raw_core/raw_core.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace qiewer::raw {
namespace {

constexpr float kHighlightThreshold = 0.995f;
constexpr std::size_t kAutoBrightHistogramBins = 4096u;
constexpr double kAutoBrightClipFraction = 0.01;

float FiniteOr(float value, float fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

float ClampNonNegative(float value) noexcept {
    return std::max(0.0f, FiniteOr(value, 0.0f));
}

std::size_t PixelIndex(std::uint32_t width, std::uint32_t row, std::uint32_t col) noexcept {
    return static_cast<std::size_t>(row) * width + col;
}

float ChannelBlack(const RawMetadata& metadata, int channel) noexcept {
    if (channel < 0 || channel > 3) {
        return 0.0f;
    }
    return ClampNonNegative(metadata.blackLevel[static_cast<std::size_t>(channel)]);
}

float NormalizeSample(std::uint16_t sample, float black, float white) noexcept {
    const float denominator = std::max(1.0f, white - black);
    return std::max(0.0f, (static_cast<float>(sample) - black) / denominator);
}

float RecoverClippedSample(const RawFrame& frame,
                           const std::vector<float>& normalized,
                           std::uint32_t row,
                           std::uint32_t col,
                           int channel,
                           float current,
                           bool* recovered) noexcept {
    const auto& meta = frame.metadata;
    if (current < kHighlightThreshold) {
        return current;
    }

    constexpr std::array<std::array<int, 2>, 8> offsets{{
        {{-2, 0}}, {{2, 0}}, {{0, -2}}, {{0, 2}},
        {{-2, -2}}, {{-2, 2}}, {{2, -2}}, {{2, 2}},
    }};
    float sum = 0.0f;
    int count = 0;
    for (const auto& offset : offsets) {
        const int rr = static_cast<int>(row) + offset[0];
        const int cc = static_cast<int>(col) + offset[1];
        if (rr < 0 || cc < 0 || rr >= static_cast<int>(meta.height) || cc >= static_cast<int>(meta.width)) {
            continue;
        }
        if (CfaChannelAt(meta, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc)) != channel) {
            continue;
        }
        const float candidate = normalized[PixelIndex(meta.width, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc))];
        if (candidate >= kHighlightThreshold || !std::isfinite(candidate)) {
            continue;
        }
        sum += candidate;
        ++count;
    }
    if (count < 2) {
        return current;
    }

    const float estimate = sum / static_cast<float>(count);
    const float repaired = std::max(0.80f, estimate);
    if (repaired < current) {
        if (recovered) {
            *recovered = true;
        }
        return repaired;
    }
    return current;
}

float InterpolateChannel(const RawMetadata& meta,
                         const std::vector<float>& mosaic,
                         std::uint32_t row,
                         std::uint32_t col,
                         int wantedChannel) noexcept {
    const int here = CfaChannelAt(meta, row, col);
    if ((wantedChannel == 1 && (here == 1 || here == 3)) || here == wantedChannel) {
        return mosaic[PixelIndex(meta.width, row, col)];
    }

    float sum = 0.0f;
    int count = 0;
    for (int dr = -1; dr <= 1; ++dr) {
        for (int dc = -1; dc <= 1; ++dc) {
            if (dr == 0 && dc == 0) {
                continue;
            }
            const int rr = static_cast<int>(row) + dr;
            const int cc = static_cast<int>(col) + dc;
            if (rr < 0 || cc < 0 || rr >= static_cast<int>(meta.height) || cc >= static_cast<int>(meta.width)) {
                continue;
            }
            const int candidateChannel = CfaChannelAt(meta, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc));
            const bool channelMatches = wantedChannel == 1
                ? (candidateChannel == 1 || candidateChannel == 3)
                : (candidateChannel == wantedChannel);
            if (!channelMatches) {
                continue;
            }
            sum += mosaic[PixelIndex(meta.width, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc))];
            ++count;
        }
    }
    if (count > 0) {
        return sum / static_cast<float>(count);
    }

    for (int dr = -2; dr <= 2; ++dr) {
        for (int dc = -2; dc <= 2; ++dc) {
            const int rr = static_cast<int>(row) + dr;
            const int cc = static_cast<int>(col) + dc;
            if (rr < 0 || cc < 0 || rr >= static_cast<int>(meta.height) || cc >= static_cast<int>(meta.width)) {
                continue;
            }
            const int candidateChannel = CfaChannelAt(meta, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc));
            const bool channelMatches = wantedChannel == 1
                ? (candidateChannel == 1 || candidateChannel == 3)
                : (candidateChannel == wantedChannel);
            if (!channelMatches) {
                continue;
            }
            sum += mosaic[PixelIndex(meta.width, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc))];
            ++count;
        }
    }
    return count > 0 ? sum / static_cast<float>(count) : 0.0f;
}

float SrgbEncode(float linear) noexcept {
    const float x = std::max(0.0f, FiniteOr(linear, 0.0f));
    if (x <= 0.0031308f) {
        return 12.92f * x;
    }
    return 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
}

float LegacyDisplayEncode(float linear) noexcept {
    const float x = std::max(0.0f, FiniteOr(linear, 0.0f));
    // LibRaw's dcraw-compatible default curve uses approximately gamma 1/2.222
    // with a 4.5 toe. Keep that display convention at the compatibility edge;
    // RawCore's owned image math remains linear.
    if (x < 0.018f) {
        return 4.5f * x;
    }
    return 1.099f * std::pow(x, 0.45f) - 0.099f;
}

float AutoBrightScale(const RawCoreResult& result) noexcept {
    const std::size_t pixels = static_cast<std::size_t>(result.width) * result.height;
    if (pixels == 0u || result.linearWorkingRgb.size() != pixels * 3u) {
        return 1.0f;
    }

    float maximum = 0.0f;
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
        const std::size_t base = pixel * 3u;
        const float peak = std::max({
            ClampNonNegative(result.linearWorkingRgb[base]),
            ClampNonNegative(result.linearWorkingRgb[base + 1u]),
            ClampNonNegative(result.linearWorkingRgb[base + 2u])});
        maximum = std::max(maximum, peak);
    }
    if (!(maximum > 1.0e-6f) || !std::isfinite(maximum)) {
        return 1.0f;
    }

    std::array<std::uint64_t, kAutoBrightHistogramBins> histogram{};
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
        const std::size_t base = pixel * 3u;
        const float peak = std::max({
            ClampNonNegative(result.linearWorkingRgb[base]),
            ClampNonNegative(result.linearWorkingRgb[base + 1u]),
            ClampNonNegative(result.linearWorkingRgb[base + 2u])});
        const float normalized = std::clamp(peak / maximum, 0.0f, 1.0f);
        const std::size_t bin = std::min<std::size_t>(
            static_cast<std::size_t>(normalized * static_cast<float>(kAutoBrightHistogramBins - 1u)),
            kAutoBrightHistogramBins - 1u);
        ++histogram[bin];
    }

    const std::uint64_t clipCount = std::max<std::uint64_t>(
        1u, static_cast<std::uint64_t>(std::ceil(static_cast<double>(pixels) * kAutoBrightClipFraction)));
    std::uint64_t accumulated = 0u;
    std::size_t percentileBin = kAutoBrightHistogramBins - 1u;
    for (std::size_t bin = kAutoBrightHistogramBins; bin-- > 0u;) {
        accumulated += histogram[bin];
        percentileBin = bin;
        if (accumulated >= clipCount) {
            break;
        }
    }
    const float percentile = maximum *
        (static_cast<float>(percentileBin + 1u) / static_cast<float>(kAutoBrightHistogramBins));
    if (!(percentile > 1.0e-6f) || !std::isfinite(percentile)) {
        return 1.0f;
    }
    return std::clamp(1.0f / percentile, 0.125f, 16.0f);
}

}  // namespace

int CfaChannelAt(const RawMetadata& metadata, std::uint32_t row, std::uint32_t col) noexcept {
    if (metadata.cfaFilters == 0 || metadata.cfaFilters < 1000U) {
        return -1;
    }
    const std::uint32_t sensorRow = row + metadata.topMargin;
    const std::uint32_t sensorCol = col + metadata.leftMargin;
    const std::uint32_t shift = (((sensorRow << 1U) & 14U) | (sensorCol & 1U)) << 1U;
    return static_cast<int>((metadata.cfaFilters >> shift) & 3U);
}

RawCoreStatus ProcessReference(const RawFrame& frame, RawCoreResult* result, std::string* error) {
    if (!result) {
        if (error) {
            *error = "null result";
        }
        return RawCoreStatus::InvalidInput;
    }
    *result = {};
    const auto& meta = frame.metadata;
    if (meta.width < 2 || meta.height < 2 || meta.whiteLevel <= 0.0f) {
        if (error) {
            *error = "invalid dimensions or white level";
        }
        return RawCoreStatus::InvalidInput;
    }
    const std::size_t pixelCount = static_cast<std::size_t>(meta.width) * meta.height;
    if (frame.samples.size() != pixelCount) {
        if (error) {
            *error = "sample count does not match visible dimensions";
        }
        return RawCoreStatus::InvalidInput;
    }
    if (meta.cfaFilters == 0 || meta.cfaFilters < 1000U) {
        if (error) {
            *error = "only classic Bayer CFA is supported by the PR05 CPU reference";
        }
        return RawCoreStatus::Unsupported;
    }

    std::vector<float> normalized(pixelCount, 0.0f);
    for (std::uint32_t row = 0; row < meta.height; ++row) {
        for (std::uint32_t col = 0; col < meta.width; ++col) {
            const std::size_t index = PixelIndex(meta.width, row, col);
            const int channel = CfaChannelAt(meta, row, col);
            if (channel < 0 || channel > 3) {
                if (error) {
                    *error = "unsupported CFA channel mapping";
                }
                return RawCoreStatus::Unsupported;
            }
            normalized[index] = NormalizeSample(frame.samples[index], ChannelBlack(meta, channel), meta.whiteLevel);
        }
    }

    for (std::uint32_t row = 0; row < meta.height; ++row) {
        for (std::uint32_t col = 0; col < meta.width; ++col) {
            const std::size_t index = PixelIndex(meta.width, row, col);
            if (normalized[index] < kHighlightThreshold) {
                continue;
            }
            ++result->metrics.clippedSamples;
            bool recovered = false;
            const int channel = CfaChannelAt(meta, row, col);
            normalized[index] = RecoverClippedSample(frame, normalized, row, col, channel, normalized[index], &recovered);
            if (recovered) {
                ++result->metrics.recoveredSamples;
            }
        }
    }

    std::array<float, 4> wb = meta.cameraWhiteBalance;
    float greenReference = 0.0f;
    int greenCount = 0;
    for (int c : {1, 3}) {
        if (std::isfinite(wb[static_cast<std::size_t>(c)]) && wb[static_cast<std::size_t>(c)] > 0.0f) {
            greenReference += wb[static_cast<std::size_t>(c)];
            ++greenCount;
        }
    }
    greenReference = greenCount > 0 ? greenReference / static_cast<float>(greenCount) : 1.0f;
    for (float& value : wb) {
        value = (std::isfinite(value) && value > 0.0f) ? value / greenReference : 1.0f;
    }

    result->width = meta.width;
    result->height = meta.height;
    result->linearWorkingRgb.resize(pixelCount * 3U);
    for (std::uint32_t row = 0; row < meta.height; ++row) {
        for (std::uint32_t col = 0; col < meta.width; ++col) {
            const float r = InterpolateChannel(meta, normalized, row, col, 0) * wb[0];
            const float g = InterpolateChannel(meta, normalized, row, col, 1) * ((wb[1] + wb[3]) * 0.5f);
            const float b = InterpolateChannel(meta, normalized, row, col, 2) * wb[2];
            const std::array<float, 4> camera{{r, g, b, g}};
            const std::size_t out = PixelIndex(meta.width, row, col) * 3U;
            for (int dst = 0; dst < 3; ++dst) {
                float value = 0.0f;
                for (int src = 0; src < 4; ++src) {
                    value += meta.cameraToWorking[static_cast<std::size_t>(dst * 4 + src)] * camera[static_cast<std::size_t>(src)];
                }
                result->linearWorkingRgb[out + static_cast<std::size_t>(dst)] = ClampNonNegative(value);
            }
        }
    }
    result->metrics.workingBytes = frame.samples.size() * sizeof(std::uint16_t)
        + normalized.size() * sizeof(float)
        + result->linearWorkingRgb.size() * sizeof(float);
    if (error) {
        error->clear();
    }
    return RawCoreStatus::Ok;
}

void EncodeLinearWorkingToSrgb8(const RawCoreResult& result, std::vector<std::uint8_t>* rgb8) {
    if (!rgb8) {
        return;
    }
    rgb8->resize(result.linearWorkingRgb.size());
    for (std::size_t i = 0; i < result.linearWorkingRgb.size(); ++i) {
        const float encoded = std::clamp(SrgbEncode(result.linearWorkingRgb[i]), 0.0f, 1.0f);
        (*rgb8)[i] = static_cast<std::uint8_t>(std::lround(encoded * 255.0f));
    }
}

void EncodeLinearWorkingToLegacyRgb8(const RawCoreResult& result, std::vector<std::uint8_t>* rgb8) {
    if (!rgb8) {
        return;
    }
    const std::size_t pixels = static_cast<std::size_t>(result.width) * result.height;
    if (pixels == 0u || result.linearWorkingRgb.size() != pixels * 3u) {
        rgb8->clear();
        return;
    }
    const float scale = AutoBrightScale(result);
    rgb8->resize(result.linearWorkingRgb.size());
    for (std::size_t i = 0; i < result.linearWorkingRgb.size(); ++i) {
        const float encoded = std::clamp(LegacyDisplayEncode(result.linearWorkingRgb[i] * scale), 0.0f, 1.0f);
        (*rgb8)[i] = static_cast<std::uint8_t>(std::lround(encoded * 255.0f));
    }
}

}  // namespace qiewer::raw
