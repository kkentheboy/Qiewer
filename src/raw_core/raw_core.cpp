#include "raw_core/raw_core.h"
#include "thread_pool.h"

#include <algorithm>
#include <atomic>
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
    if (channel < 0 || channel > 3) return 0.0f;
    return ClampNonNegative(metadata.blackLevel[static_cast<std::size_t>(channel)]);
}

float NormalizeSample(std::uint16_t sample, float black, float white) noexcept {
    const float denominator = std::max(1.0f, white - black);
    return std::max(0.0f, (static_cast<float>(sample) - black) / denominator);
}

float RecoverClippedSample(const RawMetadata& meta,
                           const std::vector<float>& normalized,
                           std::uint32_t row,
                           std::uint32_t col,
                           int channel,
                           float current,
                           bool* recovered) noexcept {
    if (current < kHighlightThreshold) return current;
    constexpr std::array<std::array<int, 2>, 8> offsets{{
        {{-2, 0}}, {{2, 0}}, {{0, -2}}, {{0, 2}},
        {{-2, -2}}, {{-2, 2}}, {{2, -2}}, {{2, 2}},
    }};
    float sum = 0.0f;
    int count = 0;
    for (const auto& offset : offsets) {
        const int rr = static_cast<int>(row) + offset[0];
        const int cc = static_cast<int>(col) + offset[1];
        if (rr < 0 || cc < 0 || rr >= static_cast<int>(meta.height) || cc >= static_cast<int>(meta.width)) continue;
        if (CfaChannelAt(meta, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc)) != channel) continue;
        const float candidate = normalized[PixelIndex(meta.width, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc))];
        if (candidate >= kHighlightThreshold || !std::isfinite(candidate)) continue;
        sum += candidate;
        ++count;
    }
    if (count < 2) return current;
    const float estimate = sum / static_cast<float>(count);
    const float repaired = std::max(0.80f, estimate);
    if (repaired < current) {
        if (recovered) *recovered = true;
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
            if (dr == 0 && dc == 0) continue;
            const int rr = static_cast<int>(row) + dr;
            const int cc = static_cast<int>(col) + dc;
            if (rr < 0 || cc < 0 || rr >= static_cast<int>(meta.height) || cc >= static_cast<int>(meta.width)) continue;
            const int candidateChannel = CfaChannelAt(meta, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc));
            const bool channelMatches = wantedChannel == 1
                ? (candidateChannel == 1 || candidateChannel == 3)
                : (candidateChannel == wantedChannel);
            if (!channelMatches) continue;
            sum += mosaic[PixelIndex(meta.width, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc))];
            ++count;
        }
    }
    if (count > 0) return sum / static_cast<float>(count);
    for (int dr = -2; dr <= 2; ++dr) {
        for (int dc = -2; dc <= 2; ++dc) {
            const int rr = static_cast<int>(row) + dr;
            const int cc = static_cast<int>(col) + dc;
            if (rr < 0 || cc < 0 || rr >= static_cast<int>(meta.height) || cc >= static_cast<int>(meta.width)) continue;
            const int candidateChannel = CfaChannelAt(meta, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc));
            const bool channelMatches = wantedChannel == 1
                ? (candidateChannel == 1 || candidateChannel == 3)
                : (candidateChannel == wantedChannel);
            if (!channelMatches) continue;
            sum += mosaic[PixelIndex(meta.width, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc))];
            ++count;
        }
    }
    return count > 0 ? sum / static_cast<float>(count) : 0.0f;
}

constexpr std::size_t kEncodeLutSize = 16384u;

const std::array<float, kEncodeLutSize>& SrgbEncodeLut() noexcept {
    static const std::array<float, kEncodeLutSize> lut = [] {
        std::array<float, kEncodeLutSize> table{};
        for (std::size_t i = 0u; i < kEncodeLutSize; ++i) {
            const float x = static_cast<float>(i) / static_cast<float>(kEncodeLutSize - 1u);
            table[i] = x <= 0.0031308f
                ? 12.92f * x
                : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
        }
        return table;
    }();
    return lut;
}

const std::array<float, kEncodeLutSize>& LegacyDisplayEncodeLut() noexcept {
    static const std::array<float, kEncodeLutSize> lut = [] {
        std::array<float, kEncodeLutSize> table{};
        for (std::size_t i = 0u; i < kEncodeLutSize; ++i) {
            const float x = static_cast<float>(i) / static_cast<float>(kEncodeLutSize - 1u);
            table[i] = x < 0.018f
                ? 4.5f * x
                : 1.099f * std::pow(x, 0.45f) - 0.099f;
        }
        return table;
    }();
    return lut;
}

float SampleClampedLut(const std::array<float, kEncodeLutSize>& lut, float x) noexcept {
    if (!std::isfinite(x) || x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    const float scaled = x * static_cast<float>(kEncodeLutSize - 1u);
    const std::size_t idx = static_cast<std::size_t>(scaled);
    const float frac = scaled - static_cast<float>(idx);
    const std::size_t next = std::min(idx + 1u, kEncodeLutSize - 1u);
    return lut[idx] + (lut[next] - lut[idx]) * frac;
}

float SrgbEncode(float linear) noexcept {
    return SampleClampedLut(SrgbEncodeLut(), linear);
}

float LegacyDisplayEncode(float linear) noexcept {
    return SampleClampedLut(LegacyDisplayEncodeLut(), linear);
}

float AutoBrightScale(std::uint32_t width,
                      std::uint32_t height,
                      const float* rgb,
                      std::size_t valueCount) noexcept {
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    if (pixels == 0u || !rgb || valueCount != pixels * 3u) return 1.0f;
    const std::size_t rowsPerSlice = std::max<std::size_t>(
        32u, (65536u + std::max<std::uint32_t>(width, 1u) - 1u) / std::max<std::uint32_t>(width, 1u));
    const std::size_t sliceCount = (static_cast<std::size_t>(height) + rowsPerSlice - 1u) / rowsPerSlice;

    std::vector<float> sliceMax(sliceCount, 0.0f);
    fasticc::ParallelFor(0u, height, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
        float localMax = 0.0f;
        for (std::size_t pixel = firstRow * width; pixel < lastRow * width; ++pixel) {
            const std::size_t base = pixel * 3u;
            const float peak = std::max({
                ClampNonNegative(rgb[base]),
                ClampNonNegative(rgb[base + 1u]),
                ClampNonNegative(rgb[base + 2u])});
            localMax = std::max(localMax, peak);
        }
        sliceMax[firstRow / rowsPerSlice] = localMax;
    });
    float maximum = 0.0f;
    for (float v : sliceMax) maximum = std::max(maximum, v);
    if (!(maximum > 1.0e-6f) || !std::isfinite(maximum)) return 1.0f;

    std::vector<std::array<std::uint64_t, kAutoBrightHistogramBins>> sliceHists(sliceCount);
    const float invMaximum = 1.0f / maximum;
    fasticc::ParallelFor(0u, height, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
        auto& hist = sliceHists[firstRow / rowsPerSlice];
        for (std::size_t pixel = firstRow * width; pixel < lastRow * width; ++pixel) {
            const std::size_t base = pixel * 3u;
            const float peak = std::max({
                ClampNonNegative(rgb[base]),
                ClampNonNegative(rgb[base + 1u]),
                ClampNonNegative(rgb[base + 2u])});
            const float normalized = std::clamp(peak * invMaximum, 0.0f, 1.0f);
            const std::size_t bin = std::min<std::size_t>(
                static_cast<std::size_t>(normalized * static_cast<float>(kAutoBrightHistogramBins - 1u)),
                kAutoBrightHistogramBins - 1u);
            ++hist[bin];
        }
    });
    std::array<std::uint64_t, kAutoBrightHistogramBins> histogram{};
    for (const auto& s : sliceHists) {
        for (std::size_t bin = 0u; bin < kAutoBrightHistogramBins; ++bin) histogram[bin] += s[bin];
    }
    const std::uint64_t clipCount = std::max<std::uint64_t>(
        1u, static_cast<std::uint64_t>(std::ceil(static_cast<double>(pixels) * kAutoBrightClipFraction)));
    std::uint64_t accumulated = 0u;
    std::size_t percentileBin = kAutoBrightHistogramBins - 1u;
    for (std::size_t bin = kAutoBrightHistogramBins; bin-- > 0u;) {
        accumulated += histogram[bin];
        percentileBin = bin;
        if (accumulated >= clipCount) break;
    }
    const float percentile = maximum *
        (static_cast<float>(percentileBin + 1u) / static_cast<float>(kAutoBrightHistogramBins));
    if (!(percentile > 1.0e-6f) || !std::isfinite(percentile)) return 1.0f;
    return std::clamp(1.0f / percentile, 0.125f, 16.0f);
}

}  // namespace

int CfaChannelAt(const RawMetadata& metadata, std::uint32_t row, std::uint32_t col) noexcept {
    if (metadata.cfaFilters == 0 || metadata.cfaFilters < 1000U) return -1;
    const std::uint32_t sensorRow = row + metadata.topMargin;
    const std::uint32_t sensorCol = col + metadata.leftMargin;
    const std::uint32_t shift = (((sensorRow << 1U) & 14U) | (sensorCol & 1U)) << 1U;
    return static_cast<int>((metadata.cfaFilters >> shift) & 3U);
}

RawCoreStatus PrepareReference(const RawFrame& frame, RawPreparedFrame* prepared, std::string* error) {
    if (!prepared) {
        if (error) *error = "null prepared frame";
        return RawCoreStatus::InvalidInput;
    }
    *prepared = {};
    const auto& meta = frame.metadata;
    float maximumBlack = 0.0f;
    bool blackLevelsValid = true;
    for (float black : meta.blackLevel) {
        if (!std::isfinite(black) || black < 0.0f) {
            blackLevelsValid = false;
            break;
        }
        maximumBlack = std::max(maximumBlack, black);
    }
    if (meta.width < 2 || meta.height < 2 || !std::isfinite(meta.whiteLevel) ||
        !blackLevelsValid || meta.whiteLevel <= maximumBlack + 1.0f) {
        if (error) *error = "invalid dimensions or RAW black/white levels";
        return RawCoreStatus::InvalidInput;
    }
    const std::size_t pixelCount = static_cast<std::size_t>(meta.width) * meta.height;
    if (frame.samples.size() != pixelCount) {
        if (error) *error = "sample count does not match visible dimensions";
        return RawCoreStatus::InvalidInput;
    }
    if (meta.cfaFilters == 0 || meta.cfaFilters < 1000U) {
        if (error) *error = "only classic Bayer CFA is supported by the PR05 CPU reference";
        return RawCoreStatus::Unsupported;
    }

    prepared->metadata = meta;
    prepared->sourceSampleBytes = frame.samples.size() * sizeof(std::uint16_t);
    for (std::uint32_t pr = 0u; pr < 2u; ++pr) {
        for (std::uint32_t pc = 0u; pc < 2u; ++pc) {
            const int ch = CfaChannelAt(meta, pr, pc);
            if (ch < 0 || ch > 3) {
                if (error) *error = "unsupported CFA channel mapping";
                return RawCoreStatus::Unsupported;
            }
        }
    }
    prepared->normalizedMosaic.assign(pixelCount, 0.0f);
    const std::size_t normRowsPerSlice = std::max<std::size_t>(
        32u, (65536u + meta.width - 1u) / meta.width);
    std::atomic_bool unsupportedChannel{false};
    fasticc::ParallelFor(0u, meta.height, normRowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            const std::uint32_t r = static_cast<std::uint32_t>(row);
            for (std::uint32_t col = 0u; col < meta.width; ++col) {
                const int channel = CfaChannelAt(meta, r, col);
                if (channel < 0 || channel > 3) {
                    unsupportedChannel.store(true, std::memory_order_relaxed);
                    return;
                }
                const std::size_t index = PixelIndex(meta.width, r, col);
                prepared->normalizedMosaic[index] = NormalizeSample(
                    frame.samples[index], ChannelBlack(meta, channel), meta.whiteLevel);
            }
        }
    });
    if (unsupportedChannel.load(std::memory_order_relaxed)) {
        if (error) *error = "unsupported CFA channel mapping";
        return RawCoreStatus::Unsupported;
    }

    // This stays intentionally sequential. PR06B does not change the frozen
    // highlight-recovery math/order; CUDA starts only after preparation.
    for (std::uint32_t row = 0; row < meta.height; ++row) {
        for (std::uint32_t col = 0; col < meta.width; ++col) {
            const std::size_t index = PixelIndex(meta.width, row, col);
            if (prepared->normalizedMosaic[index] < kHighlightThreshold) continue;
            ++prepared->metrics.clippedSamples;
            bool recovered = false;
            const int channel = CfaChannelAt(meta, row, col);
            prepared->normalizedMosaic[index] = RecoverClippedSample(
                meta, prepared->normalizedMosaic, row, col, channel,
                prepared->normalizedMosaic[index], &recovered);
            if (recovered) ++prepared->metrics.recoveredSamples;
        }
    }

    prepared->normalizedWhiteBalance = meta.cameraWhiteBalance;
    float greenReference = 0.0f;
    int greenCount = 0;
    for (int c : {1, 3}) {
        const float value = prepared->normalizedWhiteBalance[static_cast<std::size_t>(c)];
        if (std::isfinite(value) && value > 0.0f) {
            greenReference += value;
            ++greenCount;
        }
    }
    greenReference = greenCount > 0 ? greenReference / static_cast<float>(greenCount) : 1.0f;
    for (float& value : prepared->normalizedWhiteBalance) {
        value = (std::isfinite(value) && value > 0.0f) ? value / greenReference : 1.0f;
    }
    if (error) error->clear();
    return RawCoreStatus::Ok;
}

RawCoreStatus ProcessPreparedReference(
    const RawPreparedFrame& prepared,
    RawCoreResult* result,
    std::string* error) {
    if (!result) {
        if (error) *error = "null result";
        return RawCoreStatus::InvalidInput;
    }
    *result = {};
    const auto& meta = prepared.metadata;
    const std::size_t pixelCount = static_cast<std::size_t>(meta.width) * meta.height;
    if (meta.width < 2u || meta.height < 2u || prepared.normalizedMosaic.size() != pixelCount) {
        if (error) *error = "invalid prepared frame";
        return RawCoreStatus::InvalidInput;
    }

    result->width = meta.width;
    result->height = meta.height;
    result->metrics = prepared.metrics;
    result->linearWorkingRgb.resize(pixelCount * 3u);
    const auto& wb = prepared.normalizedWhiteBalance;
    const float gWb = (wb[1] + wb[3]) * 0.5f;
    const std::size_t procRowsPerSlice = std::max<std::size_t>(
        16u, (32768u + meta.width - 1u) / meta.width);

    auto isGreen = [](int ch) noexcept { return ch == 1 || ch == 3; };
    const int p00 = CfaChannelAt(meta, 0u, 0u);
    const int p01 = CfaChannelAt(meta, 0u, 1u);
    const int p10 = CfaChannelAt(meta, 1u, 0u);
    const int p11 = CfaChannelAt(meta, 1u, 1u);
    bool canonicalBayer2x2 = meta.width >= 3u && meta.height >= 3u &&
        ((p00 == 0 && p11 == 2 && isGreen(p01) && isGreen(p10)) ||
         (p00 == 2 && p11 == 0 && isGreen(p01) && isGreen(p10)) ||
         (p01 == 0 && p10 == 2 && isGreen(p00) && isGreen(p11)) ||
         (p01 == 2 && p10 == 0 && isGreen(p00) && isGreen(p11)));
    if (canonicalBayer2x2) {
        for (std::uint32_t r = 0u; r < 8u && canonicalBayer2x2; ++r) {
            for (std::uint32_t c = 0u; c < 2u; ++c) {
                if (CfaChannelAt(meta, r, c) != CfaChannelAt(meta, r & 1u, c)) {
                    canonicalBayer2x2 = false;
                    break;
                }
            }
        }
    }

    const auto& mosaic = prepared.normalizedMosaic;
    const auto writeRgb = [&](std::size_t outIdx, float camR, float camG, float camB) noexcept {
        const float c2w0 = meta.cameraToWorking[0], c2w1 = meta.cameraToWorking[1],
                    c2w2 = meta.cameraToWorking[2], c2w3 = meta.cameraToWorking[3];
        const float c2w4 = meta.cameraToWorking[4], c2w5 = meta.cameraToWorking[5],
                    c2w6 = meta.cameraToWorking[6], c2w7 = meta.cameraToWorking[7];
        const float c2w8 = meta.cameraToWorking[8], c2w9 = meta.cameraToWorking[9],
                    c2w10 = meta.cameraToWorking[10], c2w11 = meta.cameraToWorking[11];
        result->linearWorkingRgb[outIdx + 0u] = ClampNonNegative(c2w0 * camR + (c2w1 + c2w3) * camG + c2w2 * camB);
        result->linearWorkingRgb[outIdx + 1u] = ClampNonNegative(c2w4 * camR + (c2w5 + c2w7) * camG + c2w6 * camB);
        result->linearWorkingRgb[outIdx + 2u] = ClampNonNegative(c2w8 * camR + (c2w9 + c2w11) * camG + c2w10 * camB);
    };

    fasticc::ParallelFor(0u, meta.height, procRowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t rowIdx = firstRow; rowIdx < lastRow; ++rowIdx) {
            const std::uint32_t row = static_cast<std::uint32_t>(rowIdx);
            if (canonicalBayer2x2 && row >= 1u && row + 1u < meta.height) {
                // Border col 0
                {
                    const float r = InterpolateChannel(meta, mosaic, row, 0u, 0) * wb[0];
                    const float g = InterpolateChannel(meta, mosaic, row, 0u, 1) * gWb;
                    const float b = InterpolateChannel(meta, mosaic, row, 0u, 2) * wb[2];
                    writeRgb(PixelIndex(meta.width, row, 0u) * 3u, r, g, b);
                }
                const int ph0 = CfaChannelAt(meta, row & 1u, 0u);
                const int ph1 = CfaChannelAt(meta, row & 1u, 1u);
                const bool redGreenRow = (ph0 == 0 || ph1 == 0);
                const std::uint32_t stride = meta.width;
                const float* rowPrev = mosaic.data() + (rowIdx - 1u) * stride;
                const float* rowCurr = mosaic.data() + rowIdx * stride;
                const float* rowNext = mosaic.data() + (rowIdx + 1u) * stride;
                for (std::uint32_t col = 1u; col + 1u < meta.width; ++col) {
                    const int ch = (col & 1u) == 0u ? ph0 : ph1;
                    float r = 0.0f, g = 0.0f, b = 0.0f;
                    if (ch == 0) {
                        r = rowCurr[col];
                        g = (rowPrev[col] + rowNext[col] + rowCurr[col - 1u] + rowCurr[col + 1u]) * 0.25f;
                        b = (rowPrev[col - 1u] + rowPrev[col + 1u] + rowNext[col - 1u] + rowNext[col + 1u]) * 0.25f;
                    } else if (ch == 2) {
                        b = rowCurr[col];
                        g = (rowPrev[col] + rowNext[col] + rowCurr[col - 1u] + rowCurr[col + 1u]) * 0.25f;
                        r = (rowPrev[col - 1u] + rowPrev[col + 1u] + rowNext[col - 1u] + rowNext[col + 1u]) * 0.25f;
                    } else if (redGreenRow) {
                        g = rowCurr[col];
                        r = (rowCurr[col - 1u] + rowCurr[col + 1u]) * 0.5f;
                        b = (rowPrev[col] + rowNext[col]) * 0.5f;
                    } else {
                        g = rowCurr[col];
                        b = (rowCurr[col - 1u] + rowCurr[col + 1u]) * 0.5f;
                        r = (rowPrev[col] + rowNext[col]) * 0.5f;
                    }
                    writeRgb((rowIdx * stride + col) * 3u, r * wb[0], g * gWb, b * wb[2]);
                }
                // Border last col
                const std::uint32_t lastCol = meta.width - 1u;
                {
                    const float r = InterpolateChannel(meta, mosaic, row, lastCol, 0) * wb[0];
                    const float g = InterpolateChannel(meta, mosaic, row, lastCol, 1) * gWb;
                    const float b = InterpolateChannel(meta, mosaic, row, lastCol, 2) * wb[2];
                    writeRgb(PixelIndex(meta.width, row, lastCol) * 3u, r, g, b);
                }
            } else {
                for (std::uint32_t col = 0u; col < meta.width; ++col) {
                    const float r = InterpolateChannel(meta, mosaic, row, col, 0) * wb[0];
                    const float g = InterpolateChannel(meta, mosaic, row, col, 1) * gWb;
                    const float b = InterpolateChannel(meta, mosaic, row, col, 2) * wb[2];
                    writeRgb(PixelIndex(meta.width, row, col) * 3u, r, g, b);
                }
            }
        }
    });
    result->metrics.workingBytes = prepared.sourceSampleBytes
        + prepared.normalizedMosaic.size() * sizeof(float)
        + result->linearWorkingRgb.size() * sizeof(float);
    return ValidateRawCoreResult(*result, error);
}

RawCoreStatus ValidateRawCoreResult(const RawCoreResult& result, std::string* error) {
    const std::size_t pixelCount = static_cast<std::size_t>(result.width) * result.height;
    if (result.width < 2u || result.height < 2u ||
        result.linearWorkingRgb.size() != pixelCount * 3u) {
        if (error) *error = "invalid RawCore output dimensions";
        return RawCoreStatus::InvalidOutput;
    }
    std::size_t nonZeroPixels = 0u;
    float maximumValue = 0.0f;
    for (std::size_t pixel = 0u; pixel < pixelCount; ++pixel) {
        float peak = 0.0f;
        for (std::size_t channel = 0u; channel < 3u; ++channel) {
            const float value = result.linearWorkingRgb[pixel * 3u + channel];
            if (!std::isfinite(value)) {
                if (error) *error = "RawCore output contains non-finite values";
                return RawCoreStatus::InvalidOutput;
            }
            peak = std::max(peak, value);
        }
        maximumValue = std::max(maximumValue, peak);
        if (peak > 1.0e-6f) ++nonZeroPixels;
    }
    const std::size_t minimumNonZeroPixels = pixelCount >= 1024u
        ? std::max<std::size_t>(1u, pixelCount / 10000u)
        : 1u;
    if (maximumValue <= 1.0e-7f || nonZeroPixels < minimumNonZeroPixels) {
        if (error) *error = "RawCore output is structurally black";
        return RawCoreStatus::InvalidOutput;
    }
    if (error) error->clear();
    return RawCoreStatus::Ok;
}

RawCoreStatus ProcessReference(const RawFrame& frame, RawCoreResult* result, std::string* error) {
    RawPreparedFrame prepared;
    const RawCoreStatus preparedStatus = PrepareReference(frame, &prepared, error);
    if (preparedStatus != RawCoreStatus::Ok) {
        if (result) *result = {};
        return preparedStatus;
    }
    return ProcessPreparedReference(prepared, result, error);
}

void EncodeLinearWorkingToSrgb8(const RawCoreResult& result, std::vector<std::uint8_t>* rgb8) {
    if (!rgb8) return;
    const std::size_t count = result.linearWorkingRgb.size();
    rgb8->resize(count);
    (void)SrgbEncodeLut();
    const std::size_t sliceItems = std::max<std::size_t>(65536u, (count + 15u) / 16u);
    fasticc::ParallelFor(0u, count, sliceItems, [&](std::size_t begin, std::size_t end) {
        const float* src = result.linearWorkingRgb.data();
        std::uint8_t* dst = rgb8->data();
        for (std::size_t i = begin; i < end; ++i) {
            const float encoded = SrgbEncode(src[i]);
            dst[i] = static_cast<std::uint8_t>(std::lround(encoded * 255.0f));
        }
    });
}

void EncodeLinearWorkingToLegacyRgb8(
    std::uint32_t width,
    std::uint32_t height,
    const float* rgb,
    std::size_t valueCount,
    std::vector<std::uint8_t>* out) {
    if (!out) return;
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    if (pixels == 0u || !rgb || valueCount != pixels * 3u) {
        out->clear();
        return;
    }
    const float scale = AutoBrightScale(width, height, rgb, valueCount);
    out->resize(valueCount);
    (void)LegacyDisplayEncodeLut();
    const std::size_t sliceItems = std::max<std::size_t>(65536u, (valueCount + 15u) / 16u);
    fasticc::ParallelFor(0u, valueCount, sliceItems, [&](std::size_t begin, std::size_t end) {
        std::uint8_t* dst = out->data();
        for (std::size_t i = begin; i < end; ++i) {
            const float encoded = LegacyDisplayEncode(rgb[i] * scale);
            dst[i] = static_cast<std::uint8_t>(std::lround(encoded * 255.0f));
        }
    });
}

void EncodeLinearWorkingToLegacyRgb8(const RawCoreResult& result, std::vector<std::uint8_t>* rgb8) {
    EncodeLinearWorkingToLegacyRgb8(
        result.width, result.height, result.linearWorkingRgb.data(),
        result.linearWorkingRgb.size(), rgb8);
}

}  // namespace qiewer::raw
