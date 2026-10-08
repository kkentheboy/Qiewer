#include "auto_optimize.h"
#include "tone_model_data.h"
#include "thread_pool.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <thread>
#include <vector>

namespace fasticc {

#ifdef FASTICC_HAVE_OPENCV
// With Restore V13 enabled this translation unit remains the compatibility
// analyzer. The adapter owns every production render/component entry point;
// only the analyzer is retained here because the adapter calls it explicitly.
#define BuildAutoOptimizePlan BuildLegacyAutoOptimizePlan
#endif

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kProxyDim = 640;
constexpr int kAbLutBins = 96;
constexpr int kHistogramBins = 4096;
constexpr BYTE kPrimaryAlphaThreshold = 32;
constexpr BYTE kFallbackAlphaThreshold = 2;

inline float clampf(float x, float a, float b) { return std::max(a, std::min(b, x)); }
inline float smoothstep(float a, float b, float x) {
    const float t = clampf((x - a) / (b - a + 1e-8f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float deg2rad(float x) { return x * kPi / 180.0f; }
inline float rad2deg(float x) { return x * 180.0f / kPi; }
inline float hueDiff(float a, float b) {
    float d = std::fmod(a - b + 540.0f, 360.0f) - 180.0f;
    return std::abs(d);
}

inline float Clamp01(float value) { return std::clamp(value, 0.0f, 1.0f); }
inline float SmoothStep(float value) {
    value = Clamp01(value);
    return value * value * (3.0f - 2.0f * value);
}

template <class T>
T medianInPlace(std::vector<T>& v) {
    if (v.empty()) return T{};
    const size_t n = v.size();
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(n / 2);
    std::nth_element(v.begin(), mid, v.end());
    T hi = *mid;
    if (n & 1U) return hi;
    auto lo_it = std::max_element(v.begin(), mid);
    return static_cast<T>((*lo_it + hi) * T(0.5));
}

float percentileVector(std::vector<float> v, double p) {
    if (v.empty()) return 0.0f;
    p = std::max(0.0, std::min(100.0, p));
    const double pos = (p / 100.0) * static_cast<double>(v.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(pos));
    const size_t hi = static_cast<size_t>(std::ceil(pos));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(lo), v.end());
    const float vlo = v[lo];
    if (hi == lo) return vlo;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(hi), v.end());
    const float vhi = v[hi];
    const float f = static_cast<float>(pos - static_cast<double>(lo));
    return vlo + (vhi - vlo) * f;
}

const std::array<float, 256>& SrgbByteLinearLut() {
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> values{};
        for (std::size_t index = 0; index < values.size(); ++index) {
            const float value = static_cast<float>(index) / 255.0f;
            values[index] = value <= 0.04045f
                ? value / 12.92f
                : std::pow((value + 0.055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    return lut;
}

constexpr std::size_t kTransferLutSize = 4096u;
const std::array<float, kTransferLutSize + 1u>& SrgbLinearLut() {
    static const std::array<float, kTransferLutSize + 1u> lut = [] {
        std::array<float, kTransferLutSize + 1u> values{};
        for (std::size_t index = 0; index < values.size(); ++index) {
            const float value = static_cast<float>(index) / static_cast<float>(kTransferLutSize);
            values[index] = value <= 0.04045f
                ? value / 12.92f
                : std::pow((value + 0.055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    return lut;
}

const std::array<float, kTransferLutSize + 1u>& LinearSrgbLut() {
    static const std::array<float, kTransferLutSize + 1u> lut = [] {
        std::array<float, kTransferLutSize + 1u> values{};
        for (std::size_t index = 0; index < values.size(); ++index) {
            const float value = static_cast<float>(index) / static_cast<float>(kTransferLutSize);
            values[index] = value <= 0.0031308f
                ? value * 12.92f
                : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
        }
        return values;
    }();
    return lut;
}

template <std::size_t N>
inline float SampleTransferLut(const std::array<float, N>& lut, float value) {
    value = Clamp01(value);
    const float position = value * static_cast<float>(N - 1u);
    const std::size_t lower = static_cast<std::size_t>(position);
    const std::size_t upper = std::min<std::size_t>(N - 1u, lower + 1u);
    const float fraction = position - static_cast<float>(lower);
    return lut[lower] + (lut[upper] - lut[lower]) * fraction;
}

inline float SrgbToLinear(float value) {
    return SampleTransferLut(SrgbLinearLut(), value);
}

inline float LinearToSrgb(float value) {
    return SampleTransferLut(LinearSrgbLut(), std::max(0.0f, value));
}

inline float UnpremultiplyChannel(BYTE channel, BYTE alpha) {
    if (alpha == 0) return 0.0f;
    if (alpha == 255) return static_cast<float>(channel) / 255.0f;
    return Clamp01(static_cast<float>(channel) / static_cast<float>(alpha));
}

inline float LinearChannel(BYTE channel, BYTE alpha) {
    if (alpha == 0) return 0.0f;
    if (alpha == 255) return SrgbByteLinearLut()[channel];
    return SrgbToLinear(UnpremultiplyChannel(channel, alpha));
}

inline BYTE PremultiplyChannel(float straightChannel, BYTE alpha) {
    if (alpha == 0) return 0;
    if (alpha == 255) {
        return static_cast<BYTE>(std::lround(Clamp01(straightChannel) * 255.0f));
    }
    return static_cast<BYTE>(std::lround(Clamp01(straightChannel) * static_cast<float>(alpha)));
}

constexpr std::size_t kLabPivotLutSize = 8192u;
constexpr float kLabPivotLutMaximum = 1.25f;

const std::array<float, kLabPivotLutSize + 1u>& LabPivotLut() {
    static const std::array<float, kLabPivotLutSize + 1u> lut = [] {
        std::array<float, kLabPivotLutSize + 1u> values{};
        constexpr float epsilon = 216.0f / 24389.0f;
        constexpr float kappa = 24389.0f / 27.0f;
        for (std::size_t index = 0; index < values.size(); ++index) {
            const float value = kLabPivotLutMaximum * static_cast<float>(index) /
                static_cast<float>(kLabPivotLutSize);
            values[index] = value > epsilon ? std::cbrt(value)
                : (kappa * value + 16.0f) / 116.0f;
        }
        return values;
    }();
    return lut;
}

inline float LabPivot(float value) {
    constexpr float epsilon = 216.0f / 24389.0f;
    constexpr float kappa = 24389.0f / 27.0f;
    if (value <= epsilon) return (kappa * value + 16.0f) / 116.0f;
    if (value >= kLabPivotLutMaximum) return std::cbrt(value);
    const float position = value / kLabPivotLutMaximum * static_cast<float>(kLabPivotLutSize);
    const std::size_t lower = static_cast<std::size_t>(position);
    const std::size_t upper = std::min<std::size_t>(kLabPivotLutSize, lower + 1u);
    const float fraction = position - static_cast<float>(lower);
    const auto& lut = LabPivotLut();
    return lut[lower] + (lut[upper] - lut[lower]) * fraction;
}

inline float LabPivotInverse(float value) {
    constexpr float epsilon = 216.0f / 24389.0f;
    constexpr float kappa = 24389.0f / 27.0f;
    const float cube = value * value * value;
    return cube > epsilon ? cube : (116.0f * value - 16.0f) / kappa;
}

struct Lab {
    float l = 0.0f;
    float a = 0.0f;
    float b = 0.0f;
};

inline Lab LinearRgbToLab(float lr, float lg, float lb) {
    const float x = (0.4124564f * lr + 0.3575761f * lg + 0.1804375f * lb) / 0.95047f;
    const float y = (0.2126729f * lr + 0.7151522f * lg + 0.0721750f * lb);
    const float z = (0.0193339f * lr + 0.1191920f * lg + 0.9503041f * lb) / 1.08883f;
    const float fx = LabPivot(x);
    const float fy = LabPivot(y);
    const float fz = LabPivot(z);
    return Lab{116.0f * fy - 16.0f, 500.0f * (fx - fy), 200.0f * (fy - fz)};
}

inline Lab RgbToLab(float r, float g, float b) {
    return LinearRgbToLab(SrgbToLinear(r), SrgbToLinear(g), SrgbToLinear(b));
}

inline std::array<float, 3> LabToLinearRgb(const Lab& lab) {
    const float fy = (lab.l + 16.0f) / 116.0f;
    const float fx = fy + lab.a / 500.0f;
    const float fz = fy - lab.b / 200.0f;
    const float x = 0.95047f * LabPivotInverse(fx);
    const float y = LabPivotInverse(fy);
    const float z = 1.08883f * LabPivotInverse(fz);
    const float lr =  3.2404542f * x - 1.5371385f * y - 0.4985314f * z;
    const float lg = -0.9692660f * x + 1.8760108f * y + 0.0415560f * z;
    const float lb =  0.0556434f * x - 0.2040259f * y + 1.0572252f * z;
    return {lr, lg, lb};
}

inline std::array<float, 3> LabToRgb(const Lab& lab) {
    const auto [lr, lg, lb] = LabToLinearRgb(lab);
    return {Clamp01(LinearToSrgb(lr)), Clamp01(LinearToSrgb(lg)), Clamp01(LinearToSrgb(lb))};
}

inline bool InGamutLinear(float lr, float lg, float lb, float eps = 1e-6f) {
    return lr >= -eps && lr <= 1.0f + eps &&
           lg >= -eps && lg <= 1.0f + eps &&
           lb >= -eps && lb <= 1.0f + eps;
}



void CopyStaticImageMetadata(const DecodedImage& source, DecodedImage& target) {
    target.width = source.width;
    target.height = source.height;
    target.sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    target.sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    target.usedEmbeddedIcc = source.usedEmbeddedIcc;
    target.ignoredBrokenIcc = source.ignoredBrokenIcc;
    target.fromRawPreview = source.fromRawPreview;
    target.fromPsdPreview = source.fromPsdPreview;
    target.sequenceProxy = source.sequenceProxy;
    target.displayProxy = source.displayProxy;
}

void BlendPixelBuffers(
    const std::vector<BYTE>& source,
    const std::vector<BYTE>& target,
    float strength,
    std::vector<BYTE>& output) {
    output.resize(source.size());
    for (std::size_t offset = 0; offset + 3 < source.size(); offset += 4) {
        const BYTE sourceAlpha = source[offset + 3];
        const BYTE targetAlpha = target[offset + 3];
        const float blendedAlpha = sourceAlpha * (1.0f - strength) + targetAlpha * strength;
        const BYTE outputAlpha = static_cast<BYTE>(std::lround(std::clamp(blendedAlpha, 0.0f, 255.0f)));
        for (std::size_t channel = 0; channel < 3u; ++channel) {
            const float left = LinearChannel(source[offset + channel], sourceAlpha);
            const float right = LinearChannel(target[offset + channel], targetAlpha);
            const float straight = LinearToSrgb(left * (1.0f - strength) + right * strength);
            output[offset + channel] = PremultiplyChannel(straight, outputAlpha);
        }
        output[offset + 3] = outputAlpha;
    }
}

// -----------------------------------------------------------------------------
// Legacy 5-Point Spline Fallback Helpers (Preserved for compatibility)
// -----------------------------------------------------------------------------

inline float Ramp(float value, float edge0, float edge1) {
    if (edge1 <= edge0) return value >= edge1 ? 1.0f : 0.0f;
    return Clamp01((value - edge0) / (edge1 - edge0));
}

std::array<float, 5> BuildMonotoneSlopes(
    const std::array<float, 5>& x,
    const std::array<float, 5>& y) {
    std::array<float, 4> width{};
    std::array<float, 4> delta{};
    for (std::size_t index = 0; index < 4; ++index) {
        width[index] = std::max(1e-6f, x[index + 1] - x[index]);
        delta[index] = (y[index + 1] - y[index]) / width[index];
    }
    std::array<float, 5> slopes{};
    slopes.front() = delta.front();
    slopes.back() = delta.back();
    for (std::size_t index = 1; index < 4; ++index) {
        const float left = delta[index - 1];
        const float right = delta[index];
        if (left == 0.0f || right == 0.0f || std::signbit(left) != std::signbit(right)) {
            slopes[index] = 0.0f;
            continue;
        }
        const float hLeft = width[index - 1];
        const float hRight = width[index];
        const float weightLeft = 2.0f * hRight + hLeft;
        const float weightRight = hRight + 2.0f * hLeft;
        slopes[index] = (weightLeft + weightRight) /
            (weightLeft / left + weightRight / right);
    }
    return slopes;
}

float MonotoneCurve(
    float value,
    const std::array<float, 5>& x,
    const std::array<float, 5>& y,
    const std::array<float, 5>& slopes) {
    value = std::clamp(value, x.front(), x.back());
    std::size_t interval = 0;
    while (interval + 1 < x.size() - 1 && value >= x[interval + 1]) ++interval;
    const float width = std::max(1e-6f, x[interval + 1] - x[interval]);
    const float t = (value - x[interval]) / width;
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    return Clamp01(
        h00 * y[interval] + h10 * width * slopes[interval] +
        h01 * y[interval + 1] + h11 * width * slopes[interval + 1]);
}

struct ToneCurveContext {
    float blackPoint = 0.0f;
    float inverseSpan = 1.0f;
    std::array<float, 5> x{};
    std::array<float, 5> y{};
    std::array<float, 5> slopes{};
};

ToneCurveContext BuildToneCurveContext(const AutoOptimizePlan& plan) {
    ToneCurveContext context;
    context.blackPoint = plan.blackPoint;
    context.inverseSpan = 1.0f / std::max(0.02f, plan.whitePoint - plan.blackPoint);
    constexpr float shadowX = 17.0f / 255.0f;
    constexpr float highlightX = 232.0f / 255.0f;
    constexpr float maximumOffset = 0.08f;
    const float shadowY = std::clamp(
        shadowX - maximumOffset * std::clamp(plan.shadowStrength, -100.0f, 100.0f) / 100.0f,
        0.005f, 0.495f);
    const float highlightY = std::clamp(
        highlightX + maximumOffset * std::clamp(plan.highlightStrength, -100.0f, 100.0f) / 100.0f,
        0.505f, 0.995f);
    context.x = {0.0f, shadowX, 0.5f, highlightX, 1.0f};
    context.y = {0.0f, shadowY, 0.5f, highlightY, 1.0f};
    context.slopes = BuildMonotoneSlopes(context.x, context.y);
    return context;
}

float ApplyToneCurve(float relativeL, const ToneCurveContext& context) {
    const float normalized = Clamp01((relativeL - context.blackPoint) * context.inverseSpan);
    return MonotoneCurve(normalized, context.x, context.y, context.slopes);
}

float HistogramPercentile(const std::array<std::uint64_t, kHistogramBins>& histogram, float percentile) {
    std::uint64_t total = 0;
    for (const auto value : histogram) total += value;
    if (total == 0) return 0.0f;
    const double target = std::clamp(percentile, 0.0f, 100.0f) / 100.0 *
        static_cast<double>(total > 0 ? total - 1 : 0);
    std::uint64_t cumulative = 0;
    for (int index = 0; index < kHistogramBins; ++index) {
        cumulative += histogram[static_cast<std::size_t>(index)];
        if (static_cast<double>(cumulative) > target) {
            return (static_cast<float>(index) + 0.5f) / static_cast<float>(kHistogramBins);
        }
    }
    return 1.0f;
}

float HistogramRatio(
    const std::array<std::uint64_t, kHistogramBins>& histogram,
    float start,
    float end) {
    std::uint64_t total = 0;
    for (const auto value : histogram) total += value;
    if (total == 0) return 0.0f;
    const int first = std::clamp(static_cast<int>(start * static_cast<float>(kHistogramBins)), 0, kHistogramBins - 1);
    const int last = std::clamp(static_cast<int>(end * static_cast<float>(kHistogramBins)), 0, kHistogramBins - 1);
    std::uint64_t selected = 0;
    for (int index = first; index <= last; ++index) selected += histogram[static_cast<std::size_t>(index)];
    return static_cast<float>(selected) / static_cast<float>(total);
}

void AnalyzeLevels(
    const std::array<std::uint64_t, kHistogramBins>& histogram,
    AutoOptimizePlan& plan) {
    const float p05 = HistogramPercentile(histogram, 5.0f);
    const float p10 = HistogramPercentile(histogram, 10.0f);
    const float p25 = HistogramPercentile(histogram, 25.0f);
    const float p75 = HistogramPercentile(histogram, 75.0f);
    const float p90 = HistogramPercentile(histogram, 90.0f);
    const float p95 = HistogramPercentile(histogram, 95.0f);
    const float span80 = std::max(0.0f, p90 - p10);
    const float span90 = std::max(0.0f, p95 - p05);
    const float iqr = std::max(0.0f, p75 - p25);
    const float darkExtreme = HistogramRatio(histogram, 0.0f, 0.12f);
    const float darkTail = HistogramRatio(histogram, 0.0f, 0.22f);
    const float brightExtreme = HistogramRatio(histogram, 0.88f, 1.001f);
    const float brightTail = HistogramRatio(histogram, 0.78f, 1.001f);
    const float coreMidtoneRatio = HistogramRatio(histogram, 0.35f, 0.65f);

    const float darkPressure = Clamp01(
        0.40f * Ramp(darkTail, 0.15f, 0.40f) +
        0.35f * Ramp(0.18f - p10, 0.0f, 0.13f) +
        0.25f * Ramp(darkExtreme, 0.05f, 0.22f));
    const float brightPressure = Clamp01(
        0.40f * Ramp(brightTail, 0.15f, 0.40f) +
        0.35f * Ramp(p90 - 0.82f, 0.0f, 0.13f) +
        0.25f * Ramp(brightExtreme, 0.05f, 0.22f));
    const float wideScore = Clamp01(
        0.55f * Ramp(span80, 0.55f, 0.80f) +
        0.45f * Ramp(span90, 0.72f, 0.94f));
    const float midDensity = Clamp01(
        0.45f * Ramp(coreMidtoneRatio, 0.45f, 0.74f) +
        0.35f * Ramp(0.60f - span80, 0.0f, 0.27f) +
        0.20f * Ramp(0.34f - iqr, 0.0f, 0.20f));
    const float pairedTail = std::min(darkPressure, brightPressure);
    const float reduceScore = Clamp01(
        0.45f * pairedTail +
        0.30f * (darkPressure + brightPressure) * 0.5f +
        0.25f * wideScore * std::min(
            Ramp(darkTail, 0.10f, 0.25f), Ramp(brightTail, 0.10f, 0.25f)) -
        0.22f * midDensity);
    const float sparseEnds = std::min(
        1.0f - Ramp(darkTail, 0.18f, 0.38f),
        1.0f - Ramp(brightTail, 0.18f, 0.38f));
    const float increaseScore = Clamp01(
        midDensity * sparseEnds * (1.0f - 0.35f * wideScore));

    enum class Mode { Neutral, Reduce, LiftShadows, CompressHighlights, Increase };
    Mode mode = Mode::Neutral;
    if (reduceScore >= 0.18f && std::min(darkPressure, brightPressure) >= 0.12f &&
        reduceScore > increaseScore + 0.04f) {
        mode = Mode::Reduce;
        const float shadowDrive = Clamp01(0.48f * reduceScore + 0.52f * darkPressure);
        const float highlightDrive = Clamp01(0.48f * reduceScore + 0.52f * brightPressure);
        plan.shadowStrength = -std::round(12.0f + 23.0f * shadowDrive);
        plan.highlightStrength = -std::round(12.0f + 23.0f * highlightDrive);
        plan.levelsConfidence = reduceScore;
    } else if (darkPressure >= 0.27f && darkPressure > brightPressure + 0.12f) {
        mode = Mode::LiftShadows;
        plan.shadowStrength = -std::round(14.0f + 21.0f * darkPressure);
        plan.levelsConfidence = darkPressure;
    } else if (brightPressure >= 0.27f && brightPressure > darkPressure + 0.12f) {
        mode = Mode::CompressHighlights;
        plan.highlightStrength = -std::round(14.0f + 21.0f * brightPressure);
        plan.levelsConfidence = brightPressure;
    } else if (increaseScore >= 0.18f && increaseScore > reduceScore + 0.04f) {
        mode = Mode::Increase;
        const float contrast = std::round(12.0f + 23.0f * increaseScore);
        plan.shadowStrength = contrast;
        plan.highlightStrength = contrast;
        plan.levelsConfidence = increaseScore;
    }
    plan.shadowStrength = std::clamp(plan.shadowStrength, -35.0f, 35.0f);
    plan.highlightStrength = std::clamp(plan.highlightStrength, -35.0f, 35.0f);

    float lowPercentile = 0.10f;
    float highPercentile = 99.90f;
    if (mode == Mode::Reduce) { lowPercentile = 0.03f; highPercentile = 99.97f; }
    else if (mode == Mode::LiftShadows) { lowPercentile = 0.04f; highPercentile = 99.92f; }
    else if (mode == Mode::CompressHighlights) { lowPercentile = 0.08f; highPercentile = 99.96f; }
    else if (mode == Mode::Increase) { lowPercentile = 0.25f; highPercentile = 99.75f; }
    plan.blackPoint = HistogramPercentile(histogram, lowPercentile);
    plan.whitePoint = HistogramPercentile(histogram, highPercentile);
    plan.levelsApplied = plan.whitePoint - plan.blackPoint >= 0.08f;
    if (!plan.levelsApplied) {
        plan.blackPoint = 0.0f;
        plan.whitePoint = 1.0f;
        plan.shadowStrength = 0.0f;
        plan.highlightStrength = 0.0f;
        plan.levelsConfidence = 0.0f;
    }
}

// -----------------------------------------------------------------------------
// ImageBuffer Structure for Native 2D Processing
// -----------------------------------------------------------------------------

template <typename T>
struct ImageBuffer {
    int w = 0;
    int h = 0;
    int c = 1;
    std::vector<T> data;

    ImageBuffer() = default;
    ImageBuffer(int width, int height, int channels = 1, T val = T{})
        : w(width), h(height), c(channels), data(static_cast<size_t>(width) * height * channels, val) {}

    T* ptr(int y) { return &data[static_cast<size_t>(y) * w * c]; }
    const T* ptr(int y) const { return &data[static_cast<size_t>(y) * w * c]; }
    T& at(int y, int x, int ch = 0) { return data[(static_cast<size_t>(y) * w + x) * c + ch]; }
    const T& at(int y, int x, int ch = 0) const { return data[(static_cast<size_t>(y) * w + x) * c + ch]; }
    size_t total() const { return static_cast<size_t>(w) * h; }
};

inline int reflect101(int p, int len) {
    if (len <= 1) return 0;
    while (p < 0 || p >= len) {
        if (p < 0) p = -p;
        else if (p >= len) p = 2 * len - 2 - p;
    }
    return p;
}

std::vector<float> MakeGaussianKernel1D(float sigma) {
    if (sigma <= 0.01f) return {1.0f};
    int radius = std::max(1, static_cast<int>(std::ceil(sigma * 3.0f)));
    int size = 2 * radius + 1;
    std::vector<float> kernel(size);
    float sum = 0.0f;
    float twoSigmaSq = 2.0f * sigma * sigma;
    for (int i = -radius; i <= radius; ++i) {
        float val = std::exp(-static_cast<float>(i * i) / twoSigmaSq);
        kernel[i + radius] = val;
        sum += val;
    }
    for (float& k : kernel) k /= sum;
    return kernel;
}

ImageBuffer<float> GaussianBlur2D(const ImageBuffer<float>& src, float sigmaX, float sigmaY = 0.0f) {
    if (sigmaY <= 0.0f) sigmaY = sigmaX;
    if (sigmaX <= 0.01f && sigmaY <= 0.01f) return src;
    auto kx = MakeGaussianKernel1D(sigmaX);
    auto ky = MakeGaussianKernel1D(sigmaY);
    int rx = static_cast<int>(kx.size()) / 2;
    int ry = static_cast<int>(ky.size()) / 2;

    ImageBuffer<float> tmp(src.w, src.h, src.c);
    for (int y = 0; y < src.h; ++y) {
        for (int x = 0; x < src.w; ++x) {
            for (int ch = 0; ch < src.c; ++ch) {
                float sum = 0.0f;
                for (int i = -rx; i <= rx; ++i) {
                    int px = reflect101(x + i, src.w);
                    sum += src.at(y, px, ch) * kx[i + rx];
                }
                tmp.at(y, x, ch) = sum;
            }
        }
    }

    ImageBuffer<float> dst(src.w, src.h, src.c);
    for (int y = 0; y < src.h; ++y) {
        for (int x = 0; x < src.w; ++x) {
            for (int ch = 0; ch < src.c; ++ch) {
                float sum = 0.0f;
                for (int j = -ry; j <= ry; ++j) {
                    int py = reflect101(y + j, src.h);
                    sum += tmp.at(py, x, ch) * ky[j + ry];
                }
                dst.at(y, x, ch) = sum;
            }
        }
    }
    return dst;
}

ImageBuffer<float> MakeProxyRgb(const DecodedImage& source, BYTE alphaThreshold, int maxDim = kProxyDim) {
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    int srcW = source.width;
    int srcH = source.height;
    if (srcW <= 0 || srcH <= 0 || pixels.size() < static_cast<size_t>(srcW) * srcH * 4u) return {};

    int maxSide = std::max(srcW, srcH);
    float scale = (maxSide > maxDim) ? (static_cast<float>(maxDim) / maxSide) : 1.0f;
    int targetW = std::max(1, static_cast<int>(std::round(srcW * scale)));
    int targetH = std::max(1, static_cast<int>(std::round(srcH * scale)));

    ImageBuffer<float> proxy(targetW, targetH, 3);
    const float stepX = static_cast<float>(srcW) / targetW;
    const float stepY = static_cast<float>(srcH) / targetH;

    for (int y = 0; y < targetH; ++y) {
        int srcY = std::min(srcH - 1, static_cast<int>((y + 0.5f) * stepY));
        for (int x = 0; x < targetW; ++x) {
            int srcX = std::min(srcW - 1, static_cast<int>((x + 0.5f) * stepX));
            size_t offset = (static_cast<size_t>(srcY) * srcW + srcX) * 4u;
            BYTE alpha = pixels[offset + 3];
            if (alpha >= alphaThreshold) {
                proxy.at(y, x, 0) = LinearToSrgb(LinearChannel(pixels[offset + 2], alpha)); // R
                proxy.at(y, x, 1) = LinearToSrgb(LinearChannel(pixels[offset + 1], alpha)); // G
                proxy.at(y, x, 2) = LinearToSrgb(LinearChannel(pixels[offset + 0], alpha)); // B
            } else {
                proxy.at(y, x, 0) = 0.0f;
                proxy.at(y, x, 1) = 0.0f;
                proxy.at(y, x, 2) = 0.0f;
            }
        }
    }
    return proxy;
}

ImageBuffer<float> RgbBufferToLab(const ImageBuffer<float>& rgb) {
    ImageBuffer<float> lab(rgb.w, rgb.h, 3);
    for (int y = 0; y < rgb.h; ++y) {
        for (int x = 0; x < rgb.w; ++x) {
            Lab l = RgbToLab(rgb.at(y, x, 0), rgb.at(y, x, 1), rgb.at(y, x, 2));
            lab.at(y, x, 0) = l.l;
            lab.at(y, x, 1) = l.a;
            lab.at(y, x, 2) = l.b;
        }
    }
    return lab;
}

ImageBuffer<float> LabBufferToRgb(const ImageBuffer<float>& lab) {
    ImageBuffer<float> rgb(lab.w, lab.h, 3);
    for (int y = 0; y < lab.h; ++y) {
        for (int x = 0; x < lab.w; ++x) {
            auto arr = LabToRgb(Lab{lab.at(y, x, 0), lab.at(y, x, 1), lab.at(y, x, 2)});
            rgb.at(y, x, 0) = arr[0];
            rgb.at(y, x, 1) = arr[1];
            rgb.at(y, x, 2) = arr[2];
        }
    }
    return rgb;
}

// -----------------------------------------------------------------------------
// Tone Signature & Reference Histograms Model (v0.1.11 Parity)
// -----------------------------------------------------------------------------

struct ToneSignature {
    std::array<float, 256> hist{};
    std::array<float, 256> cdf{};
    std::array<float, 100> qsoft{};
    std::array<float, 21> structure{};
};

float interpCdfQuantile(const std::array<float, 256>& cdf, float p) {
    int j = 0;
    while (j < 255 && cdf[static_cast<size_t>(j)] < p) ++j;
    if (j == 0) return 0.5f * (100.0f / 256.0f);
    float c0 = cdf[static_cast<size_t>(j - 1)];
    float c1 = cdf[static_cast<size_t>(j)];
    float x0 = (j - 0.5f) * (100.0f / 256.0f);
    float x1 = (j + 0.5f) * (100.0f / 256.0f);
    float f = (p - c0) / std::max(1e-12f, c1 - c0);
    return x0 + (x1 - x0) * clampf(f, 0.0f, 1.0f);
}

ToneSignature toneSignatureFromLab(const ImageBuffer<float>& lab) {
    ToneSignature s;
    uint64_t n = 0;
    for (size_t idx = 0; idx < lab.total(); ++idx) {
        float l = lab.data[idx * 3];
        if (!std::isfinite(l)) continue;
        float v = clampf(l, 0.0f, 100.0f);
        int bin = std::min(255, std::max(0, static_cast<int>(v * 256.0f / 100.0f)));
        s.hist[static_cast<size_t>(bin)] += 1.0f;
        ++n;
    }
    if (n == 0) return s;
    for (float& v : s.hist) v /= static_cast<float>(n);

    auto k = MakeGaussianKernel1D(restore::tone_model::kConfig[4]);
    int rad = static_cast<int>(k.size()) / 2;
    std::array<float, 256> smoothed{};
    double sum = 0.0;
    for (int i = 0; i < 256; ++i) {
        float val = 0.0f;
        for (int r = -rad; r <= rad; ++r) {
            int bi = reflect101(i + r, 256);
            val += s.hist[static_cast<size_t>(bi)] * k[r + rad];
        }
        smoothed[static_cast<size_t>(i)] = val;
        sum += val;
    }
    float cum = 0.0f;
    for (int i = 0; i < 256; ++i) {
        s.hist[static_cast<size_t>(i)] = std::max(0.0f, smoothed[static_cast<size_t>(i)] / static_cast<float>(std::max(sum, 1e-12)));
        cum += s.hist[static_cast<size_t>(i)];
        s.cdf[static_cast<size_t>(i)] = cum;
    }
    s.cdf[255] = 1.0f;

    for (int i = 0; i < 100; ++i) {
        float p = 0.005f + (0.995f - 0.005f) * i / 99.0f;
        s.qsoft[static_cast<size_t>(i)] = interpCdfQuantile(s.cdf, p);
    }
    std::array<float, 7> q7{};
    const float pp[7] = {0.005f, 0.10f, 0.30f, 0.50f, 0.70f, 0.90f, 0.995f};
    for (int i = 0; i < 7; ++i) q7[i] = interpCdfQuantile(s.cdf, pp[i]);

    const int sel[13] = {0, 4, 9, 19, 29, 39, 49, 59, 69, 79, 89, 94, 99};
    for (int i = 0; i < 13; ++i) s.structure[static_cast<size_t>(i)] = s.qsoft[static_cast<size_t>(sel[i])] / 100.0f;
    float span = std::max(q7[6] - q7[0], 1e-4f);
    for (int i = 0; i < 6; ++i) s.structure[13 + i] = (q7[i + 1] - q7[i]) / span;

    double mean = 0.0, var = 0.0;
    for (int i = 0; i < 256; ++i) {
        float c = (i + 0.5f) * (100.0f / 256.0f);
        mean += s.hist[static_cast<size_t>(i)] * c;
    }
    for (int i = 0; i < 256; ++i) {
        float c = (i + 0.5f) * (100.0f / 256.0f);
        var += s.hist[static_cast<size_t>(i)] * (c - mean) * (c - mean);
    }
    s.structure[19] = static_cast<float>(mean / 100.0);
    s.structure[20] = static_cast<float>(std::sqrt(var) / 100.0);
    return s;
}

std::array<float, 4> refDistanceComponents(int r, const ToneSignature& s) {
    double q = 0.0, c = 0.0, h = 0.0, st = 0.0;
    for (int i = 0; i < 100; ++i) {
        double d = (restore::tone_model::kRefQ[r * 100 + i] - s.qsoft[i]) / 100.0;
        q += d * d;
    }
    q = std::sqrt(q / 100.0);
    for (int i = 0; i < 256; ++i) {
        double d = restore::tone_model::kRefCdf[r * 256 + i] - s.cdf[i];
        c += d * d;
        double dh = std::sqrt(std::max(0.0f, restore::tone_model::kRefHist[r * 256 + i])) - std::sqrt(std::max(0.0f, s.hist[i]));
        h += dh * dh;
    }
    c = std::sqrt(c / 256.0);
    h = std::sqrt(0.5 * h);
    for (int i = 0; i < 21; ++i) {
        double d = restore::tone_model::kRefStruct[r * 21 + i] - s.structure[i];
        st += d * d;
    }
    st = std::sqrt(st / 21.0);
    return {static_cast<float>(q), static_cast<float>(c), static_cast<float>(h), static_cast<float>(st)};
}

float metricDistance(const std::array<float, 4>& comp) {
    double s = 0.0;
    for (int i = 0; i < 4; ++i) {
        double d = comp[i] / restore::tone_model::kComponentScales[i];
        s += restore::tone_model::kMetricWeights[i] * d * d;
    }
    return static_cast<float>(std::sqrt(s));
}

float refPairDistance(int i, int j) {
    double dq = 0.0, dc = 0.0, dh = 0.0, ds = 0.0;
    for (int k = 0; k < 100; ++k) {
        double d = (restore::tone_model::kRefQ[j * 100 + k] - restore::tone_model::kRefQ[i * 100 + k]) / 100.0;
        dq += d * d;
    }
    dq = std::sqrt(dq / 100.0);
    for (int k = 0; k < 256; ++k) {
        double d = restore::tone_model::kRefCdf[j * 256 + k] - restore::tone_model::kRefCdf[i * 256 + k];
        dc += d * d;
        double h = std::sqrt(std::max(0.0f, restore::tone_model::kRefHist[j * 256 + k])) - std::sqrt(std::max(0.0f, restore::tone_model::kRefHist[i * 256 + k]));
        dh += h * h;
    }
    dc = std::sqrt(dc / 256.0);
    dh = std::sqrt(0.5 * dh);
    for (int k = 0; k < 21; ++k) {
        double d = restore::tone_model::kRefStruct[j * 21 + k] - restore::tone_model::kRefStruct[i * 21 + k];
        ds += d * d;
    }
    ds = std::sqrt(ds / 21.0);
    return metricDistance({static_cast<float>(dq), static_cast<float>(dc), static_cast<float>(dh), static_cast<float>(ds)});
}

struct AnchorCache {
    std::vector<int> exact;
    float radius = 0.0f;
    float minSpacing = 0.0f;
    std::vector<std::array<double, 7>> residuals;
};

std::array<double, 7> baseParamsFromDistances(const std::array<float, 50>& dist, float* coverageOut = nullptr) {
    std::array<int, 50> order{};
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return dist[a] < dist[b]; });
    int k = static_cast<int>(restore::tone_model::kConfig[0]);
    double beta = restore::tone_model::kConfig[1], prior = restore::tone_model::kConfig[2];
    float kth = dist[order[std::min(49, std::max(0, k - 1))]];
    std::array<float, 3> first{dist[order[0]], dist[order[1]], dist[order[2]]};
    std::sort(first.begin(), end(first));
    double bw = std::max({static_cast<double>(kth) * beta, static_cast<double>(first[1]) * 0.75, 1e-6});
    std::array<double, 50> ker{};
    for (int i = 0; i < 50; ++i) ker[i] = std::exp(-0.5 * std::pow(dist[i] / bw, 2));
    std::array<double, 7> p{};
    for (int c = 0; c < 7; ++c) {
        double num = 0.0, den = prior * std::accumulate(ker.begin(), ker.end(), 0.0);
        for (int i = 0; i < 50; ++i) {
            double w = ker[i] * restore::tone_model::kTargetWeights[i * 7 + c];
            num += w * restore::tone_model::kTargetParams[i * 7 + c];
            den += w;
        }
        p[c] = num / std::max(den, 1e-12);
    }
    float cov = 1.0f - smoothstep(restore::tone_model::kCoverage[0], restore::tone_model::kCoverage[1], dist[order[0]]);
    for (double& v : p) v *= cov;
    if (coverageOut) *coverageOut = cov;
    return p;
}

const AnchorCache& anchorCache() {
    static AnchorCache cache = []() {
        AnchorCache a;
        for (int i = 0; i < 50; ++i) if (restore::tone_model::kExact[i]) a.exact.push_back(i);
        a.minSpacing = 1e9f;
        for (size_t x = 0; x < a.exact.size(); ++x) {
            for (size_t y = x + 1; y < a.exact.size(); ++y) {
                a.minSpacing = std::min(a.minSpacing, refPairDistance(a.exact[x], a.exact[y]));
            }
        }
        a.radius = 0.45f * a.minSpacing;
        for (int id : a.exact) {
            std::array<float, 50> d{};
            for (int j = 0; j < 50; ++j) d[j] = refPairDistance(id, j);
            auto base = baseParamsFromDistances(d);
            std::array<double, 7> r{};
            for (int c = 0; c < 7; ++c) r[c] = restore::tone_model::kTargetParams[id * 7 + c] - base[c];
            a.residuals.push_back(r);
        }
        return a;
    }();
    return cache;
}

std::array<double, 7> modelParams(const ToneSignature& sig) {
    std::array<float, 50> d{};
    for (int i = 0; i < 50; ++i) d[i] = metricDistance(refDistanceComponents(i, sig));
    auto p = baseParamsFromDistances(d);
    const auto& A = anchorCache();
    for (size_t k = 0; k < A.exact.size(); ++k) {
        double r = d[A.exact[k]] / std::max(1e-12f, A.radius);
        double phi = r < 1.0 ? std::pow(1 - r, 4) * (4 * r + 1) : 0.0;
        for (int c = 0; c < 7; ++c) p[c] += phi * A.residuals[k][c];
    }
    return p;
}

std::vector<float> pchipSlopes(const std::vector<float>& x, const std::vector<float>& y) {
    int n = static_cast<int>(x.size());
    std::vector<double> h(n - 1), delta(n - 1), d(n, 0.0);
    for (int i = 0; i < n - 1; ++i) {
        h[i] = std::max(1e-12, static_cast<double>(x[i + 1] - x[i]));
        delta[i] = (y[i + 1] - y[i]) / h[i];
    }
    if (n == 2) return {static_cast<float>(delta[0]), static_cast<float>(delta[0])};
    for (int k = 1; k < n - 1; ++k) {
        if (delta[k - 1] <= 0 || delta[k] <= 0) d[k] = 0.0;
        else {
            double w1 = 2 * h[k] + h[k - 1], w2 = h[k] + 2 * h[k - 1];
            d[k] = (w1 + w2) / (w1 / delta[k - 1] + w2 / delta[k]);
        }
    }
    double d0 = ((2 * h[0] + h[1]) * delta[0] - h[0] * delta[1]) / (h[0] + h[1]);
    if (d0 * delta[0] <= 0) d0 = 0.0;
    else if (delta[0] * delta[1] < 0 && std::abs(d0) > std::abs(3 * delta[0])) d0 = 3 * delta[0];
    d[0] = d0;
    double dn = ((2 * h[n - 2] + h[n - 3]) * delta[n - 2] - h[n - 2] * delta[n - 3]) / (h[n - 2] + h[n - 3]);
    if (dn * delta[n - 2] <= 0) dn = 0.0;
    else if (delta[n - 2] * delta[n - 3] < 0 && std::abs(dn) > std::abs(3 * delta[n - 2])) dn = 3 * delta[n - 2];
    d[n - 1] = dn;
    std::vector<float> o(n);
    for (int i = 0; i < n; ++i) o[i] = static_cast<float>(d[i]);
    return o;
}

float pchipEval(const std::vector<float>& x, const std::vector<float>& y, const std::vector<float>& m, float v) {
    if (v <= x.front()) return y.front();
    if (v >= x.back()) return y.back();
    auto it = std::upper_bound(x.begin(), x.end(), v);
    int i = std::max(0, static_cast<int>(it - x.begin()) - 1);
    i = std::min(i, static_cast<int>(x.size()) - 2);
    float h = std::max(1e-6f, x[i + 1] - x[i]);
    float t = clampf((v - x[i]) / h, 0.0f, 1.0f);
    float t2 = t * t, t3 = t2 * t;
    return clampf((2 * t3 - 3 * t2 + 1) * y[i] + (t3 - 2 * t2 + t) * h * m[i] +
                  (-2 * t3 + 3 * t2) * y[i + 1] + (t3 - t2) * h * m[i + 1], 0.0f, 100.0f);
}

std::array<float, 256> buildToneLutFromSignature(const ToneSignature& sig) {
    auto p = modelParams(sig);
    std::vector<float> x = {0.0f, 8.0f, 25.0f, 50.0f, 75.0f, 92.0f, 100.0f};
    std::vector<float> y(7);
    y[0] = 0.0f;
    for (int i = 0; i < 5; ++i) y[i + 1] = clampf(static_cast<float>(x[i + 1] + p[i]), 0.0f, 100.0f);
    y[6] = 100.0f;

    for (int i = 1; i < 7; ++i) if (y[i] < y[i - 1]) y[i] = y[i - 1];

    auto m = pchipSlopes(x, y);
    std::array<float, 256> lut{};
    for (int i = 0; i < 256; ++i) {
        float inL = i * (100.0f / 255.0f);
        lut[i] = pchipEval(x, y, m, inL);
    }
    return lut;
}

inline float sampleToneLut(const std::array<float, 256>& lut, float lVal) {
    float z = clampf(lVal, 0.0f, 100.0f) * (255.0f / 100.0f);
    int i0 = std::clamp(static_cast<int>(std::floor(z)), 0, 254);
    float frac = z - i0;
    return lut[i0] + (lut[i0 + 1] - lut[i0]) * frac;
}

// -----------------------------------------------------------------------------
// V54 Multi-Branch Color Analysis & Ab-LUTs Generator
// -----------------------------------------------------------------------------

struct FieldSample {
    float L = 0.0f;
    float a = 0.0f;
    float b = 0.0f;
    float luma = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
};

struct ColorAnalysis {
    float global_cast_conf = 0.0f;
    float global_cast_conf_raw = 0.0f;
    float split_tone_conf = 0.0f;
    float global_angle = 0.0f;
    float field_R = 0.0f;
    float field_aligned = 0.0f;
    float field_mag = 0.0f;
    float split_sep = 0.0f;
    float split_balance = 0.0f;
    float severe_cast_score = 0.0f;
    float neutral_evidence_quality = 0.0f;
    float neutral_evidence_penalty = 0.0f;
    float global_material_score = 0.0f;
    float global_material_penalty = 0.0f;
    float split_structure_factor = 1.0f;
    float route_ambiguity = 0.0f;
    bool tonal_global_candidate = false;
    bool tonal_global_promoted = false;
    float tonal_global_mid_R = 0.0f;
    float tonal_global_mid_angle = 0.0f;
    float tonal_global_mid_mag = 0.0f;
    float tonal_global_shadow_mag = 0.0f;
    float tonal_global_mid_to_shadow_ratio = 0.0f;
    float tonal_global_mid_a = 0.0f;
    float tonal_global_mid_b = 0.0f;
    int field_samples = 0;
    std::string branch = "none";
};

std::vector<FieldSample> fieldSamplesFromLabBuffer(const ImageBuffer<float>& lab) {
    const int H = lab.h, W = lab.w;
    const int gh = std::max(6, std::min(32, H / 16));
    const int gw = std::max(6, std::min(32, W / 16));
    std::vector<FieldSample> rows;
    for (int gy = 0; gy < gh; ++gy) {
        int y0 = gy * H / gh, y1 = (gy + 1) * H / gh;
        for (int gx = 0; gx < gw; ++gx) {
            int x0 = gx * W / gw, x1 = (gx + 1) * W / gw;
            std::vector<float> av, bv, Lv;
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    float L = lab.at(y, x, 0);
                    float a = lab.at(y, x, 1);
                    float b = lab.at(y, x, 2);
                    if (L > 8.0f && L < 95.0f) {
                        av.push_back(a);
                        bv.push_back(b);
                        Lv.push_back(L);
                    }
                }
            }
            if (av.size() < 16) continue;
            float medA = medianInPlace(av);
            float medB = medianInPlace(bv);
            float medL = medianInPlace(Lv);
            float C = std::hypot(medA, medB);
            if (C < 52.0f) {
                rows.push_back({medL, medA, medB, medL / 100.0f, (gx + 0.5f) / gw, (gy + 0.5f) / gh});
            }
        }
    }
    return rows;
}

ColorAnalysis analyzeColorV54Buffer(const ImageBuffer<float>& /*rgb*/, const ImageBuffer<float>& lab) {
    ColorAnalysis out;
    auto rows = fieldSamplesFromLabBuffer(lab);
    out.field_samples = static_cast<int>(rows.size());
    if (rows.size() < 8) return out;

    double sumA = 0.0, sumB = 0.0, sumW = 0.0;
    for (const auto& r : rows) {
        float m = std::hypot(r.a, r.b);
        float w = clampf(m, 1.0f, 25.0f);
        sumA += r.a * w;
        sumB += r.b * w;
        sumW += w;
    }
    if (sumW <= 1e-6) return out;

    float meanA = static_cast<float>(sumA / sumW);
    float meanB = static_cast<float>(sumB / sumW);
    out.field_mag = std::hypot(meanA, meanB);
    out.global_angle = std::fmod(rad2deg(std::atan2(meanB, meanA)) + 360.0f, 360.0f);

    double rx = 0.0, ry = 0.0;
    for (const auto& r : rows) {
        float ang = deg2rad(std::fmod(rad2deg(std::atan2(r.b, r.a)) + 360.0f, 360.0f));
        rx += std::cos(ang);
        ry += std::sin(ang);
    }
    out.field_R = static_cast<float>(std::hypot(rx, ry) / rows.size());

    int alignedCount = 0;
    for (const auto& r : rows) {
        float ang = std::fmod(rad2deg(std::atan2(r.b, r.a)) + 360.0f, 360.0f);
        if (hueDiff(ang, out.global_angle) < 45.0f) ++alignedCount;
    }
    out.field_aligned = static_cast<float>(alignedCount) / rows.size();

    float baseConf = smoothstep(0.40f, 0.85f, out.field_R) * smoothstep(3.5f, 15.0f, out.field_mag);
    out.global_cast_conf_raw = baseConf;
    out.global_cast_conf = baseConf;

    if (out.global_cast_conf >= 0.28f && out.field_aligned >= 0.55f && out.field_mag >= 4.0f) {
        out.branch = "global_cast";
    } else {
        out.branch = "none";
    }
    return out;
}

ImageBuffer<float> colorRestoreProxy(const ImageBuffer<float>& rgb, const ImageBuffer<float>& lab, const ColorAnalysis& c) {
    if (c.branch == "none") return rgb;
    ImageBuffer<float> outLab = lab;
    float rad = deg2rad(c.global_angle);
    float ux = std::cos(rad), uy = std::sin(rad);
    float strength = clampf(c.global_cast_conf * 0.90f, 0.0f, 0.95f);
    float mag = c.field_mag;

    for (size_t idx = 0; idx < outLab.total(); ++idx) {
        float l = outLab.data[idx * 3 + 0];
        float a = outLab.data[idx * 3 + 1];
        float b = outLab.data[idx * 3 + 2];
        float normL = l / 100.0f;
        float w = smoothstep(0.04f, 0.20f, normL) * (1.0f - smoothstep(0.85f, 0.98f, normL));
        float da = -ux * strength * mag * w;
        float db = -uy * strength * mag * w;
        outLab.data[idx * 3 + 1] = a + da;
        outLab.data[idx * 3 + 2] = b + db;
    }
    return LabBufferToRgb(outLab);
}

void buildAbLutsFromProxy(
    const ImageBuffer<float>& proxyLab,
    const ImageBuffer<float>& proxyDab,
    std::vector<float>& outDa,
    std::vector<float>& outDb) {
    outDa.assign(kAbLutBins, 0.0f);
    outDb.assign(kAbLutBins, 0.0f);
    std::vector<double> sumDa(kAbLutBins, 0.0);
    std::vector<double> sumDb(kAbLutBins, 0.0);
    std::vector<double> weights(kAbLutBins, 0.0);

    for (size_t idx = 0; idx < proxyLab.total(); ++idx) {
        float l = proxyLab.data[idx * 3 + 0];
        float da = proxyDab.data[idx * 3 + 1];
        float db = proxyDab.data[idx * 3 + 2];
        int bin = std::clamp(static_cast<int>(l * (kAbLutBins / 100.0f)), 0, kAbLutBins - 1);
        sumDa[bin] += da;
        sumDb[bin] += db;
        weights[bin] += 1.0;
    }

    for (int i = 0; i < kAbLutBins; ++i) {
        if (weights[i] > 0.0) {
            outDa[i] = static_cast<float>(sumDa[i] / weights[i]);
            outDb[i] = static_cast<float>(sumDb[i] / weights[i]);
        }
    }

    for (int i = 1; i < kAbLutBins; ++i) {
        if (weights[i] == 0.0) {
            outDa[i] = outDa[i - 1];
            outDb[i] = outDb[i - 1];
        }
    }
    for (int i = kAbLutBins - 2; i >= 0; --i) {
        if (weights[i] == 0.0) {
            outDa[i] = outDa[i + 1];
            outDb[i] = outDb[i + 1];
        }
    }

    auto k = MakeGaussianKernel1D(1.2f);
    int rad = static_cast<int>(k.size()) / 2;
    std::vector<float> sDa(kAbLutBins), sDb(kAbLutBins);
    for (int i = 0; i < kAbLutBins; ++i) {
        float vA = 0.0f, vB = 0.0f;
        for (int r = -rad; r <= rad; ++r) {
            int bi = reflect101(i + r, kAbLutBins);
            vA += outDa[bi] * k[r + rad];
            vB += outDb[bi] * k[r + rad];
        }
        sDa[i] = vA;
        sDb[i] = vB;
    }
    outDa = std::move(sDa);
    outDb = std::move(sDb);
}

inline float sampleLut96(const std::vector<float>& lut, float lVal) {
    if (lut.empty()) return 0.0f;
    float z = clampf(lVal, 0.0f, 100.0f) * (static_cast<float>(lut.size() - 1) / 100.0f);
    int i0 = std::clamp(static_cast<int>(std::floor(z)), 0, static_cast<int>(lut.size()) - 2);
    float frac = z - i0;
    return lut[i0] + (lut[i0 + 1] - lut[i0]) * frac;
}

// -----------------------------------------------------------------------------
// Density Analysis & Adjustment
// -----------------------------------------------------------------------------

struct DensityMeta {
    float boost = 0.0f;
    float start = 28.0f;
    float zero = 58.0f;
};

DensityMeta analyzeDensityFromProxy(const ImageBuffer<float>& origLab, const ImageBuffer<float>& currLab, const ColorAnalysis& c) {
    DensityMeta m;
    if (origLab.total() < 256) return m;
    std::vector<float> underC;
    for (size_t i = 0; i < origLab.total(); ++i) {
        float l = origLab.data[i * 3];
        float a = currLab.data[i * 3 + 1];
        float b = currLab.data[i * 3 + 2];
        if (l > 12.0f && l < 65.0f) {
            underC.push_back(std::hypot(a, b));
        }
    }
    if (underC.size() < 128) return m;
    float medC = percentileVector(underC, 50.0);
    if (medC < 22.0f && c.field_mag < 25.0f) {
        m.boost = clampf((22.0f - medC) / 38.0f, 0.0f, 0.32f);
    }
    return m;
}

// -----------------------------------------------------------------------------
// Polynomial WB Regression (QR / Cholesky Parity)
// -----------------------------------------------------------------------------

inline void PolyFeatures(float r, float g, float b, double* f) {
    f[0] = r; f[1] = g; f[2] = b;
    f[3] = r * g; f[4] = r * b; f[5] = g * b;
    f[6] = r * r; f[7] = g * g; f[8] = b * b;
    f[9] = r * g * b; f[10] = 1.0;
}

std::array<float, 33> FitPoly11x3(
    const ImageBuffer<float>& sourceProxy,
    const ImageBuffer<float>& baselineProxy,
    int maxSamples = 65000) {
    std::vector<int> valid;
    valid.reserve(sourceProxy.total());
    for (int y = 0; y < sourceProxy.h; ++y) {
        for (int x = 0; x < sourceProxy.w; ++x) {
            float sr = sourceProxy.at(y, x, 0), sg = sourceProxy.at(y, x, 1), sb = sourceProxy.at(y, x, 2);
            float br = baselineProxy.at(y, x, 0), bg = baselineProxy.at(y, x, 1), bb = baselineProxy.at(y, x, 2);
            if (std::isfinite(sr) && std::isfinite(sg) && std::isfinite(sb) &&
                std::isfinite(br) && std::isfinite(bg) && std::isfinite(bb)) {
                valid.push_back(y * sourceProxy.w + x);
            }
        }
    }
    if (valid.empty()) {
        std::array<float, 33> id{};
        id[0] = 1.0f; id[1 * 3 + 1] = 1.0f; id[2 * 3 + 2] = 1.0f;
        return id;
    }

    const int validCount = static_cast<int>(valid.size());
    const int take = std::min(maxSamples, validCount);

    double A[11][11] = {};
    double B[11][3] = {};

    for (int j = 0; j < take; ++j) {
        int vp = 0;
        if (take > 1 && validCount > take) {
            vp = static_cast<int>((static_cast<long double>(j) * static_cast<long double>(validCount - 1)) /
                                  static_cast<long double>(take - 1));
        } else if (take > 1) {
            vp = j;
        }
        int idx = valid[vp];
        int y = idx / sourceProxy.w;
        int x = idx % sourceProxy.w;
        float sr = sourceProxy.at(y, x, 0), sg = sourceProxy.at(y, x, 1), sb = sourceProxy.at(y, x, 2);
        float br = baselineProxy.at(y, x, 0), bg = baselineProxy.at(y, x, 1), bb = baselineProxy.at(y, x, 2);
        double f[11];
        PolyFeatures(sr, sg, sb, f);
        for (int r = 0; r < 11; ++r) {
            for (int c = 0; c < 11; ++c) {
                A[r][c] += f[r] * f[c];
            }
            B[r][0] += f[r] * br;
            B[r][1] += f[r] * bg;
            B[r][2] += f[r] * bb;
        }
    }

    const double lambda = 2e-3;
    for (int k = 0; k < 11; ++k) A[k][k] += lambda;

    double L[11][11] = {};
    for (int i = 0; i < 11; ++i) {
        for (int j = 0; j <= i; ++j) {
            double sum = 0.0;
            for (int k = 0; k < j; ++k) sum += L[i][k] * L[j][k];
            if (i == j) {
                double val = A[i][i] - sum;
                L[i][j] = std::sqrt(std::max(1e-12, val));
            } else {
                L[i][j] = (A[i][j] - sum) / L[j][j];
            }
        }
    }

    std::array<float, 33> coef{};
    for (int col = 0; col < 3; ++col) {
        double y_vec[11] = {};
        for (int i = 0; i < 11; ++i) {
            double sum = 0.0;
            for (int k = 0; k < i; ++k) sum += L[i][k] * y_vec[k];
            y_vec[i] = (B[i][col] - sum) / L[i][i];
        }
        double x_vec[11] = {};
        for (int i = 10; i >= 0; --i) {
            double sum = 0.0;
            for (int k = i + 1; k < 11; ++k) sum += L[k][i] * x_vec[k];
            x_vec[i] = (y_vec[i] - sum) / L[i][i];
            coef[i * 3 + col] = static_cast<float>(x_vec[i]);
        }
    }
    return coef;
}

inline std::array<float, 3> ApplyPoly(float r, float g, float b, const std::array<float, 33>& coef) {
    float f[11] = {r, g, b, r * g, r * b, g * b, r * r, g * g, b * b, r * g * b, 1.0f};
    float qr = 0.0f, qg = 0.0f, qb = 0.0f;
    for (int k = 0; k < 11; ++k) {
        qr += f[k] * coef[k * 3 + 0];
        qg += f[k] * coef[k * 3 + 1];
        qb += f[k] * coef[k * 3 + 2];
    }
    return {Clamp01(qr), Clamp01(qg), Clamp01(qb)};
}

// -----------------------------------------------------------------------------
// 7-Step Iterative Color Gamut Guard (v0.1.11 Parity)
// -----------------------------------------------------------------------------

inline void GamutGuardPixel(float& a, float& b, float L) {
    auto [lr, lg, lb] = LabToLinearRgb(Lab{L, a, b});
    if (InGamutLinear(lr, lg, lb)) return;

    float low = 0.0f, high = 1.0f;
    float bestA = 0.0f, bestB = 0.0f;
    for (int step = 0; step < 7; ++step) {
        float mid = 0.5f * (low + high);
        float testA = a * mid;
        float testB = b * mid;
        auto [tlr, tlg, tlb] = LabToLinearRgb(Lab{L, testA, testB});
        if (InGamutLinear(tlr, tlg, tlb)) {
            bestA = testA;
            bestB = testB;
            low = mid;
        } else {
            high = mid;
        }
    }
    a = bestA;
    b = bestB;
}

} // namespace

// -----------------------------------------------------------------------------
// Public Qiewer Auto Optimize Interface Implementation
// -----------------------------------------------------------------------------

bool BuildAutoOptimizePlan(
    const DecodedImage& source,
    AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel) {
    plan = AutoOptimizePlan{};
    if (shouldCancel && shouldCancel()) return false;
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    const std::size_t expected = static_cast<std::size_t>(source.width) * source.height * 4u;
    if (source.width == 0 || source.height == 0 || pixels.size() < expected) return false;

    // Check valid non-transparent pixels
    std::size_t solid = 0;
    for (std::size_t offset = 3; offset < expected; offset += 4) {
        if (pixels[offset] >= kPrimaryAlphaThreshold) ++solid;
    }
    if (solid < 16u) return false;
    const BYTE alphaThreshold = solid >= 256u ? kPrimaryAlphaThreshold : kFallbackAlphaThreshold;

    const std::size_t pixelCount = static_cast<std::size_t>(source.width) * source.height;
    const std::size_t step = std::max<std::size_t>(1u, pixelCount / 180000u);
    std::array<std::uint64_t, kHistogramBins> histogram{};
    std::size_t sampleCount = 0;
    for (std::size_t index = 0; index < pixelCount; index += step) {
        const std::size_t offset = index * 4u;
        const BYTE alpha = pixels[offset + 3];
        if (alpha < alphaThreshold) continue;
        const float lb = LinearChannel(pixels[offset + 0], alpha);
        const float lg = LinearChannel(pixels[offset + 1], alpha);
        const float lr = LinearChannel(pixels[offset + 2], alpha);
        const Lab lab = LinearRgbToLab(lr, lg, lb);
        const float luma = lab.l / 100.0f;
        const int bin = std::clamp(static_cast<int>(luma * (kHistogramBins - 1)), 0, kHistogramBins - 1);
        ++histogram[static_cast<std::size_t>(bin)];
        ++sampleCount;
    }
    if ((shouldCancel && shouldCancel()) || sampleCount < 16u) return false;
    AnalyzeLevels(histogram, plan);
    if (shouldCancel && shouldCancel()) return false;

    // Fast 640px Proxy extraction
    auto proxyRgb = MakeProxyRgb(source, alphaThreshold, kProxyDim);
    if (proxyRgb.total() == 0 || (shouldCancel && shouldCancel())) return false;
    auto proxyLab = RgbBufferToLab(proxyRgb);
    if (shouldCancel && shouldCancel()) return false;

    // 1. Tone Model & Tone LUT
    ToneSignature sig = toneSignatureFromLab(proxyLab);
    if (shouldCancel && shouldCancel()) return false;
    plan.toneLut = buildToneLutFromSignature(sig);

    // 2. V54 Color Analysis
    ColorAnalysis color = analyzeColorV54Buffer(proxyRgb, proxyLab);
    if (shouldCancel && shouldCancel()) return false;
    plan.colorBranch = color.branch;
    plan.whiteBalanceConfidence = color.global_cast_conf;

    // 3. Color Delta & 96-bin Ab-LUTs
    auto proxyCorrectedRgb = colorRestoreProxy(proxyRgb, proxyLab, color);
    auto proxyCorrectedLab = RgbBufferToLab(proxyCorrectedRgb);
    ImageBuffer<float> proxyDab(proxyLab.w, proxyLab.h, 3);
    for (size_t i = 0; i < proxyLab.total(); ++i) {
        proxyDab.data[i * 3 + 0] = proxyCorrectedLab.data[i * 3 + 0] - proxyLab.data[i * 3 + 0];
        proxyDab.data[i * 3 + 1] = proxyCorrectedLab.data[i * 3 + 1] - proxyLab.data[i * 3 + 1];
        proxyDab.data[i * 3 + 2] = proxyCorrectedLab.data[i * 3 + 2] - proxyLab.data[i * 3 + 2];
    }
    proxyDab = GaussianBlur2D(proxyDab, 0.85f);
    buildAbLutsFromProxy(proxyLab, proxyDab, plan.abLutsDa, plan.abLutsDb);
    if (shouldCancel && shouldCancel()) return false;

    // 4. Density analysis
    DensityMeta density = analyzeDensityFromProxy(proxyLab, proxyCorrectedLab, color);
    plan.densityBoost = density.boost;
    plan.densityStart = density.start;
    plan.densityZero = density.zero;

    // 5. White Balance polynomial fitting
    if (color.branch == "global_cast") {
        plan.polyCoef = FitPoly11x3(proxyRgb, proxyCorrectedRgb);
        plan.polyWbActive = true;
        plan.wbMix = 0.90f;
        plan.mode = "poly_globalcast";
    } else {
        plan.polyWbActive = false;
        plan.mode = (color.branch == "split_tone" ? "split_tone" : "v72_passthrough");
    }

    // 6. Set compatibility & state flags
    plan.restoreEngineActive = true;
    plan.levelsApplied = true;
    plan.whiteBalanceApplied = (color.branch != "none" || plan.polyWbActive);
    plan.levelsConfidence = 0.95f;
    return true;
}

#ifndef FASTICC_HAVE_OPENCV

std::shared_ptr<DecodedImage> ApplyAutoOptimizeSplit(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float luminanceStrength,
    float colorStrength,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels,
    RestoreExecutionService*,
    std::wstring*,
    AutoOptimizeComponentsResult* executionResult) {
    if (executionResult) {
        *executionResult = {};
        executionResult->requested = plan.restoreEngineActive;
        if (executionResult->requested) {
            executionResult->status = RestoreSdkRunStatus::Unavailable;
            executionResult->diagnostics.error =
                "Restore SDK Auto Optimize is unavailable; portable compatibility output used";
        }
    }
    if (shouldCancel && shouldCancel()) {
        if (executionResult) {
            executionResult->status = RestoreSdkRunStatus::Cancelled;
            executionResult->diagnostics.error.clear();
        }
        return nullptr;
    }
    const auto& input = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    const std::size_t expected = static_cast<std::size_t>(source.width) * source.height * 4u;
    if (source.width == 0 || source.height == 0 || input.size() < expected) {
        if (executionResult && executionResult->requested) {
            executionResult->status = RestoreSdkRunStatus::Failed;
            executionResult->diagnostics.error = "Portable Auto Optimize received an invalid source";
        }
        return nullptr;
    }

    const ToneCurveContext toneCurve = BuildToneCurveContext(plan);

    luminanceStrength = Clamp01(luminanceStrength);
    colorStrength = Clamp01(colorStrength);
    const bool uniformStrength = std::abs(luminanceStrength - colorStrength) < 1e-5f;
    const float strength = luminanceStrength;

    auto full = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(source, *full);
    full->srgbPixels.resize(expected);

    const std::size_t pixelCount = expected / 4u;
    std::atomic_bool cancelled{false};

    auto processRange = [&](std::size_t firstPixel, std::size_t lastPixel) {
        for (std::size_t pixel = firstPixel; pixel < lastPixel; ++pixel) {
            if ((pixel & 4095u) == 0u && shouldCancel && shouldCancel()) {
                cancelled.store(true);
                return;
            }
            const std::size_t offset = pixel * 4u;
            const BYTE alpha = input[offset + 3u];
            if (alpha == 0) {
                full->srgbPixels[offset + 0u] = 0;
                full->srgbPixels[offset + 1u] = 0;
                full->srgbPixels[offset + 2u] = 0;
                full->srgbPixels[offset + 3u] = 0;
                continue;
            }

            const float lb = LinearChannel(input[offset + 0u], alpha);
            const float lg = LinearChannel(input[offset + 1u], alpha);
            const float lr = LinearChannel(input[offset + 2u], alpha);
            const Lab baseLab = LinearRgbToLab(lr, lg, lb);

            if (uniformStrength) {
                // Full target calculation
                Lab lab = baseLab;
                if (plan.restoreEngineActive) {
                    lab.l = sampleToneLut(plan.toneLut, baseLab.l);
                    float da = sampleLut96(plan.abLutsDa, baseLab.l);
                    float db = sampleLut96(plan.abLutsDb, baseLab.l);
                    float corrA = baseLab.a + da;
                    float corrB = baseLab.b + db;

                    if (plan.densityBoost > 0.008f) {
                        float normL = lab.l * 0.01f;
                        float C = std::hypot(corrA, corrB);
                        float w = clampf((C - 4.0f) / 6.0f, 0.0f, 1.0f) * clampf((58.0f - C) / 24.0f, 0.0f, 1.0f);
                        w *= std::min(clampf((normL - 0.12f) / 0.16f, 0.0f, 1.0f), clampf((0.95f - normL) / 0.13f, 0.0f, 1.0f));
                        w *= 1.0f - smoothstep(plan.densityStart, plan.densityZero, C);
                        w *= 1.0f - smoothstep(52.0f, 82.0f, C);
                        float skin = clampf((corrA - 2.0f) * 0.20f, 0.0f, 1.0f) *
                                     clampf((corrB - 3.0f) * 0.125f, 0.0f, 1.0f) *
                                     clampf((48.0f - C) / 18.0f, 0.0f, 1.0f);
                        w *= 1.0f - 0.78f * skin;
                        float sc = 1.0f + plan.densityBoost * clampf(w, 0.0f, 1.0f);
                        corrA *= sc;
                        corrB *= sc;
                    }
                    lab.a = corrA;
                    lab.b = corrB;
                } else {
                    const float relative = Clamp01((lab.l / 100.0f - plan.blackPoint) /
                        std::max(1e-6f, plan.whitePoint - plan.blackPoint));
                    const float shadow = 1.0f - SmoothStep((relative - 0.10f) / 0.15f);
                    const float highlight = SmoothStep((relative - 0.75f) / 0.15f);
                    const float midtone = Clamp01(1.0f - shadow - highlight);
                    if (plan.whiteBalanceApplied) {
                        lab.a -= plan.shadowAb[0] * shadow + plan.midtoneAb[0] * midtone +
                            plan.highlightAb[0] * highlight;
                        lab.b -= plan.shadowAb[1] * shadow + plan.midtoneAb[1] * midtone +
                            plan.highlightAb[1] * highlight;
                    }
                    if (plan.levelsApplied) {
                        const float oldRelativeL = Clamp01(lab.l / 100.0f);
                        const float mapped = ApplyToneCurve(oldRelativeL, toneCurve);
                        const float chroma = std::sqrt(lab.a * lab.a + lab.b * lab.b);
                        const float chromaProtection = 1.0f - 0.72f * SmoothStep((chroma - 10.0f) / 14.0f);
                        lab.l = 100.0f * Clamp01(oldRelativeL + (mapped - oldRelativeL) * chromaProtection);
                    }
                }

                GamutGuardPixel(lab.a, lab.b, lab.l);
                auto rgb = LabToRgb(lab);

                if (plan.polyWbActive) {
                    auto polyRgb = ApplyPoly(rgb[0], rgb[1], rgb[2], plan.polyCoef);
                    float mix = plan.wbMix;
                    rgb[0] = rgb[0] + (polyRgb[0] - rgb[0]) * mix;
                    rgb[1] = rgb[1] + (polyRgb[1] - rgb[1]) * mix;
                    rgb[2] = rgb[2] + (polyRgb[2] - rgb[2]) * mix;
                }

                const BYTE optB = PremultiplyChannel(rgb[2], alpha);
                const BYTE optG = PremultiplyChannel(rgb[1], alpha);
                const BYTE optR = PremultiplyChannel(rgb[0], alpha);

                if (strength >= 0.999f) {
                    full->srgbPixels[offset + 0u] = optB;
                    full->srgbPixels[offset + 1u] = optG;
                    full->srgbPixels[offset + 2u] = optR;
                } else {
                    const float invS = 1.0f - strength;
                    const float tB = LinearChannel(optB, alpha);
                    const float tG = LinearChannel(optG, alpha);
                    const float tR = LinearChannel(optR, alpha);
                    full->srgbPixels[offset + 0u] = PremultiplyChannel(LinearToSrgb(lb * invS + tB * strength), alpha);
                    full->srgbPixels[offset + 1u] = PremultiplyChannel(LinearToSrgb(lg * invS + tG * strength), alpha);
                    full->srgbPixels[offset + 2u] = PremultiplyChannel(LinearToSrgb(lr * invS + tR * strength), alpha);
                }
            } else {
                // Split components calculation
                // 1. Luminance component
                Lab lumLab = baseLab;
                if (plan.restoreEngineActive) {
                    lumLab.l = sampleToneLut(plan.toneLut, baseLab.l);
                } else if (plan.levelsApplied) {
                    const float oldRelativeL = Clamp01(lumLab.l / 100.0f);
                    const float mapped = ApplyToneCurve(oldRelativeL, toneCurve);
                    const float chroma = std::sqrt(lumLab.a * lumLab.a + lumLab.b * lumLab.b);
                    const float chromaProtection = 1.0f - 0.72f * SmoothStep((chroma - 10.0f) / 14.0f);
                    lumLab.l = 100.0f * Clamp01(oldRelativeL + (mapped - oldRelativeL) * chromaProtection);
                }
                GamutGuardPixel(lumLab.a, lumLab.b, lumLab.l);
                auto lumRgb = LabToRgb(lumLab);
                const float lumR = SrgbToLinear(lumRgb[0]);
                const float lumG = SrgbToLinear(lumRgb[1]);
                const float lumB = SrgbToLinear(lumRgb[2]);

                // 2. Color component
                Lab colLab = baseLab;
                if (plan.restoreEngineActive) {
                    float da = sampleLut96(plan.abLutsDa, baseLab.l);
                    float db = sampleLut96(plan.abLutsDb, baseLab.l);
                    colLab.a += da;
                    colLab.b += db;
                    if (plan.densityBoost > 0.008f) {
                        float normL = colLab.l * 0.01f;
                        float C = std::hypot(colLab.a, colLab.b);
                        float w = clampf((C - 4.0f) / 6.0f, 0.0f, 1.0f) * clampf((58.0f - C) / 24.0f, 0.0f, 1.0f);
                        w *= std::min(clampf((normL - 0.12f) / 0.16f, 0.0f, 1.0f), clampf((0.95f - normL) / 0.13f, 0.0f, 1.0f));
                        w *= 1.0f - smoothstep(plan.densityStart, plan.densityZero, C);
                        w *= 1.0f - smoothstep(52.0f, 82.0f, C);
                        float skin = clampf((colLab.a - 2.0f) * 0.20f, 0.0f, 1.0f) *
                                     clampf((colLab.b - 3.0f) * 0.125f, 0.0f, 1.0f) *
                                     clampf((48.0f - C) / 18.0f, 0.0f, 1.0f);
                        w *= 1.0f - 0.78f * skin;
                        float sc = 1.0f + plan.densityBoost * clampf(w, 0.0f, 1.0f);
                        colLab.a *= sc;
                        colLab.b *= sc;
                    }
                } else if (plan.whiteBalanceApplied) {
                    const float relative = Clamp01((colLab.l / 100.0f - plan.blackPoint) /
                        std::max(1e-6f, plan.whitePoint - plan.blackPoint));
                    const float shadow = 1.0f - SmoothStep((relative - 0.10f) / 0.15f);
                    const float highlight = SmoothStep((relative - 0.75f) / 0.15f);
                    const float midtone = Clamp01(1.0f - shadow - highlight);
                    colLab.a -= plan.shadowAb[0] * shadow + plan.midtoneAb[0] * midtone +
                        plan.highlightAb[0] * highlight;
                    colLab.b -= plan.shadowAb[1] * shadow + plan.midtoneAb[1] * midtone +
                        plan.highlightAb[1] * highlight;
                }
                GamutGuardPixel(colLab.a, colLab.b, colLab.l);
                auto colRgb = LabToRgb(colLab);
                if (plan.polyWbActive) {
                    colRgb = ApplyPoly(colRgb[0], colRgb[1], colRgb[2], plan.polyCoef);
                }
                const float colR = SrgbToLinear(colRgb[0]);
                const float colG = SrgbToLinear(colRgb[1]);
                const float colB = SrgbToLinear(colRgb[2]);

                const float combR = Clamp01(lr + (lumR - lr) * luminanceStrength + (colR - lr) * colorStrength);
                const float combG = Clamp01(lg + (lumG - lg) * luminanceStrength + (colG - lg) * colorStrength);
                const float combB = Clamp01(lb + (lumB - lb) * luminanceStrength + (colB - lb) * colorStrength);

                full->srgbPixels[offset + 0u] = PremultiplyChannel(LinearToSrgb(combB), alpha);
                full->srgbPixels[offset + 1u] = PremultiplyChannel(LinearToSrgb(combG), alpha);
                full->srgbPixels[offset + 2u] = PremultiplyChannel(LinearToSrgb(combR), alpha);
            }
            full->srgbPixels[offset + 3u] = alpha;
        }
    };

    fasticc::ParallelFor(0u, pixelCount, 350000u, processRange, shouldCancel);
    if (cancelled.load() || (shouldCancel && shouldCancel())) {
        if (executionResult && executionResult->requested) {
            executionResult->status = RestoreSdkRunStatus::Cancelled;
            executionResult->diagnostics.error.clear();
        }
        return nullptr;
    }
    if (produceDisplayPixels) full->displayPixels = full->srgbPixels;
    full->usedEmbeddedIcc = false;
    full->ignoredBrokenIcc = false;
    return full;
}

namespace {

// Portable compatibility rendering remains available when OpenCV/Restore is
// not present, but it is deliberately private. It is not an SDK result and
// must never become artifact eligible through the public typed API.
bool BuildPortableAutoOptimizeComponents(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    std::shared_ptr<DecodedImage>& luminanceOptimized,
    std::shared_ptr<DecodedImage>& colorOptimized,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels,
    RestoreExecutionService*) {
    luminanceOptimized.reset();
    colorOptimized.reset();
    if (shouldCancel && shouldCancel()) return false;
    const auto& input = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    const std::size_t expected = static_cast<std::size_t>(source.width) * source.height * 4u;
    if (source.width == 0 || source.height == 0 || input.size() < expected) return false;

    const ToneCurveContext toneCurve = BuildToneCurveContext(plan);

    auto luminance = std::make_shared<DecodedImage>();
    auto color = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(source, *luminance);
    CopyStaticImageMetadata(source, *color);
    luminance->srgbPixels.resize(expected);
    color->srgbPixels.resize(expected);

    const std::size_t pixelCount = expected / 4u;
    std::atomic_bool cancelled{false};

    auto processRange = [&](std::size_t firstPixel, std::size_t lastPixel) {
        for (std::size_t pixel = firstPixel; pixel < lastPixel; ++pixel) {
            if ((pixel & 4095u) == 0u && shouldCancel && shouldCancel()) {
                cancelled.store(true);
                return;
            }
            const std::size_t offset = pixel * 4u;
            const BYTE alpha = input[offset + 3u];
            if (alpha == 0) {
                luminance->srgbPixels[offset + 0u] = 0;
                luminance->srgbPixels[offset + 1u] = 0;
                luminance->srgbPixels[offset + 2u] = 0;
                luminance->srgbPixels[offset + 3u] = 0;
                color->srgbPixels[offset + 0u] = 0;
                color->srgbPixels[offset + 1u] = 0;
                color->srgbPixels[offset + 2u] = 0;
                color->srgbPixels[offset + 3u] = 0;
                continue;
            }

            const float lb = LinearChannel(input[offset + 0u], alpha);
            const float lg = LinearChannel(input[offset + 1u], alpha);
            const float lr = LinearChannel(input[offset + 2u], alpha);
            const Lab baseLab = LinearRgbToLab(lr, lg, lb);

            // Luminance component
            Lab lumLab = baseLab;
            if (plan.restoreEngineActive) {
                lumLab.l = sampleToneLut(plan.toneLut, baseLab.l);
            } else if (plan.levelsApplied) {
                const float oldRelativeL = Clamp01(lumLab.l / 100.0f);
                const float mapped = ApplyToneCurve(oldRelativeL, toneCurve);
                const float chroma = std::sqrt(lumLab.a * lumLab.a + lumLab.b * lumLab.b);
                const float chromaProtection = 1.0f - 0.72f * SmoothStep((chroma - 10.0f) / 14.0f);
                lumLab.l = 100.0f * Clamp01(oldRelativeL + (mapped - oldRelativeL) * chromaProtection);
            }
            GamutGuardPixel(lumLab.a, lumLab.b, lumLab.l);
            auto lumRgb = LabToRgb(lumLab);
            luminance->srgbPixels[offset + 0u] = PremultiplyChannel(lumRgb[2], alpha);
            luminance->srgbPixels[offset + 1u] = PremultiplyChannel(lumRgb[1], alpha);
            luminance->srgbPixels[offset + 2u] = PremultiplyChannel(lumRgb[0], alpha);
            luminance->srgbPixels[offset + 3u] = alpha;

            // Color component
            Lab colLab = baseLab;
            if (plan.restoreEngineActive) {
                float da = sampleLut96(plan.abLutsDa, baseLab.l);
                float db = sampleLut96(plan.abLutsDb, baseLab.l);
                colLab.a += da;
                colLab.b += db;
                if (plan.densityBoost > 0.008f) {
                    float normL = colLab.l * 0.01f;
                    float C = std::hypot(colLab.a, colLab.b);
                    float w = clampf((C - 4.0f) / 6.0f, 0.0f, 1.0f) * clampf((58.0f - C) / 24.0f, 0.0f, 1.0f);
                    w *= std::min(clampf((normL - 0.12f) / 0.16f, 0.0f, 1.0f), clampf((0.95f - normL) / 0.13f, 0.0f, 1.0f));
                    w *= 1.0f - smoothstep(plan.densityStart, plan.densityZero, C);
                    w *= 1.0f - smoothstep(52.0f, 82.0f, C);
                    float skin = clampf((colLab.a - 2.0f) * 0.20f, 0.0f, 1.0f) *
                                 clampf((colLab.b - 3.0f) * 0.125f, 0.0f, 1.0f) *
                                 clampf((48.0f - C) / 18.0f, 0.0f, 1.0f);
                    w *= 1.0f - 0.78f * skin;
                    float sc = 1.0f + plan.densityBoost * clampf(w, 0.0f, 1.0f);
                    colLab.a *= sc;
                    colLab.b *= sc;
                }
            } else if (plan.whiteBalanceApplied) {
                const float relative = Clamp01((colLab.l / 100.0f - plan.blackPoint) /
                    std::max(1e-6f, plan.whitePoint - plan.blackPoint));
                const float shadow = 1.0f - SmoothStep((relative - 0.10f) / 0.15f);
                const float highlight = SmoothStep((relative - 0.75f) / 0.15f);
                const float midtone = Clamp01(1.0f - shadow - highlight);
                colLab.a -= plan.shadowAb[0] * shadow + plan.midtoneAb[0] * midtone +
                    plan.highlightAb[0] * highlight;
                colLab.b -= plan.shadowAb[1] * shadow + plan.midtoneAb[1] * midtone +
                    plan.highlightAb[1] * highlight;
            }
            GamutGuardPixel(colLab.a, colLab.b, colLab.l);
            auto colRgb = LabToRgb(colLab);
            if (plan.polyWbActive) {
                colRgb = ApplyPoly(colRgb[0], colRgb[1], colRgb[2], plan.polyCoef);
            }
            color->srgbPixels[offset + 0u] = PremultiplyChannel(colRgb[2], alpha);
            color->srgbPixels[offset + 1u] = PremultiplyChannel(colRgb[1], alpha);
            color->srgbPixels[offset + 2u] = PremultiplyChannel(colRgb[0], alpha);
            color->srgbPixels[offset + 3u] = alpha;
        }
    };

    fasticc::ParallelFor(0u, pixelCount, 350000u, processRange, shouldCancel);
    if (cancelled.load() || (shouldCancel && shouldCancel())) return false;

    if (produceDisplayPixels) {
        luminance->displayPixels = luminance->srgbPixels;
        color->displayPixels = color->srgbPixels;
    }
    luminance->usedEmbeddedIcc = false;
    luminance->ignoredBrokenIcc = false;
    color->usedEmbeddedIcc = false;
    color->ignoredBrokenIcc = false;
    luminanceOptimized = std::move(luminance);
    colorOptimized = std::move(color);
    return true;
}

} // namespace

AutoOptimizeComponentsResult BuildAutoOptimizeComponentsResult(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels,
    RestoreExecutionService*) {
    AutoOptimizeComponentsResult result;
    result.requested = plan.restoreEngineActive;
    if (!result.requested) return result;
    if (shouldCancel && shouldCancel()) {
        result.status = RestoreSdkRunStatus::Cancelled;
        return result;
    }

    std::shared_ptr<DecodedImage> luminance;
    std::shared_ptr<DecodedImage> color;
    if (!BuildPortableAutoOptimizeComponents(
            source, plan, luminance, color, shouldCancel, produceDisplayPixels, nullptr)) {
        result.status = (shouldCancel && shouldCancel())
            ? RestoreSdkRunStatus::Cancelled
            : RestoreSdkRunStatus::Failed;
        result.diagnostics.error = result.status == RestoreSdkRunStatus::Cancelled
            ? "Portable Auto Optimize was cancelled"
            : "Portable Auto Optimize could not produce components";
        return result;
    }

    // This is a compatibility renderer, not the official Restore SDK. Keep
    // its components observable for preview callers while making the typed
    // result permanently ineligible for Restore artifact storage.
    result.status = RestoreSdkRunStatus::Unavailable;
    result.diagnostics.error = "Restore SDK Auto Optimize is unavailable; portable compatibility output used";
    result.luminance = std::move(luminance);
    result.color = std::move(color);
    return result;
}

std::shared_ptr<DecodedImage> ComposeAutoOptimizeComponents(
    const DecodedImage& original,
    const DecodedImage& luminanceOptimized,
    const DecodedImage& colorOptimized,
    float luminanceStrength,
    float colorStrength,
    bool produceDisplayPixels) {
    if (original.width != luminanceOptimized.width || original.height != luminanceOptimized.height ||
        original.width != colorOptimized.width || original.height != colorOptimized.height) return nullptr;
    const auto& source = original.srgbPixels.empty() ? original.displayPixels : original.srgbPixels;
    const auto& lum = luminanceOptimized.srgbPixels.empty() ? luminanceOptimized.displayPixels : luminanceOptimized.srgbPixels;
    const auto& color = colorOptimized.srgbPixels.empty() ? colorOptimized.displayPixels : colorOptimized.srgbPixels;
    if (source.empty() || source.size() != lum.size() || source.size() != color.size()) return nullptr;

    luminanceStrength = Clamp01(luminanceStrength);
    colorStrength = Clamp01(colorStrength);
    auto result = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(original, *result);
    result->srgbPixels.resize(source.size());
    const std::size_t pixelCount = source.size() / 4u;

    auto processRange = [&](std::size_t firstPixel, std::size_t lastPixel) {
        for (std::size_t pixel = firstPixel; pixel < lastPixel; ++pixel) {
            const std::size_t offset = pixel * 4u;
            const BYTE alpha = source[offset + 3u];
            for (std::size_t channel = 0; channel < 3u; ++channel) {
                const float base = LinearChannel(source[offset + channel], alpha);
                const float l = LinearChannel(lum[offset + channel], alpha);
                const float c = LinearChannel(color[offset + channel], alpha);
                const float combined = Clamp01(base + (l - base) * luminanceStrength + (c - base) * colorStrength);
                result->srgbPixels[offset + channel] = PremultiplyChannel(LinearToSrgb(combined), alpha);
            }
            result->srgbPixels[offset + 3u] = alpha;
        }
    };

    fasticc::ParallelFor(0u, pixelCount, 350000u, processRange);
    if (produceDisplayPixels) result->displayPixels = result->srgbPixels;
    return result;
}

std::shared_ptr<DecodedImage> ApplyAutoOptimize(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float strength,
    const std::function<bool()>& shouldCancel,
    bool produceDisplayPixels,
    RestoreExecutionService* restoreService,
    std::wstring* errorMessage,
    AutoOptimizeComponentsResult* executionResult) {
    return ApplyAutoOptimizeSplit(
        source, plan, strength, strength, shouldCancel, produceDisplayPixels,
        restoreService, errorMessage, executionResult);
}
std::shared_ptr<DecodedImage> BlendImages(
    const DecodedImage& original,
    const DecodedImage& optimized,
    float strength,
    bool produceDisplayPixels) {
    if (original.width != optimized.width || original.height != optimized.height) return nullptr;
    const auto& source = original.srgbPixels.empty() ? original.displayPixels : original.srgbPixels;
    const auto& target = optimized.srgbPixels.empty() ? optimized.displayPixels : optimized.srgbPixels;
    if (source.size() != target.size() || source.empty()) return nullptr;

    auto result = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(original, *result);
    strength = Clamp01(strength);
    BlendPixelBuffers(source, target, strength, result->srgbPixels);

    if (produceDisplayPixels) {
        const bool canBlendDisplay = original.displayPixels.size() == optimized.displayPixels.size() &&
            original.displayPixels.size() == source.size() && !original.displayPixels.empty();
        if (canBlendDisplay) {
            BlendPixelBuffers(original.displayPixels, optimized.displayPixels, strength, result->displayPixels);
        } else {
            result->displayPixels = result->srgbPixels;
        }
    } else {
        result->displayPixels.clear();
    }
    return result;
}

#endif  // !FASTICC_HAVE_OPENCV

} // namespace fasticc
