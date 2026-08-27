#include "custom_compression.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fasticc {
namespace {

struct PpiAnchor { double cm; double ppi; };

constexpr PpiAnchor kPpiAnchors[] = {
    {10.0, 300.0},
    {20.0, 300.0},
    {35.0, 255.0},
    {50.0, 220.0},
    {75.0, 185.0},
    {100.0, 165.0},
    {150.0, 135.0},
    {200.0, 110.0},
    {300.0, 90.0}
};

std::uint32_t SafeRoundPixels(double value) noexcept {
    if (!std::isfinite(value) || value < 1.0) return 0u;
    constexpr double maximum = static_cast<double>(std::numeric_limits<std::uint32_t>::max());
    if (value > maximum) return 0u;
    return static_cast<std::uint32_t>(std::max(1.0, std::floor(value + 0.5)));
}

} // namespace

double RecommendedPrintPpi(double longSideCentimeters) noexcept {
    if (!std::isfinite(longSideCentimeters) || longSideCentimeters <= 0.0) return 0.0;
    if (longSideCentimeters <= kPpiAnchors[0].cm) return kPpiAnchors[0].ppi;
    for (std::size_t index = 1u; index < sizeof(kPpiAnchors) / sizeof(kPpiAnchors[0]); ++index) {
        if (longSideCentimeters <= kPpiAnchors[index].cm) {
            const PpiAnchor& left = kPpiAnchors[index - 1u];
            const PpiAnchor& right = kPpiAnchors[index];
            const double t = (longSideCentimeters - left.cm) / (right.cm - left.cm);
            return left.ppi + (right.ppi - left.ppi) * t;
        }
    }
    return kPpiAnchors[sizeof(kPpiAnchors) / sizeof(kPpiAnchors[0]) - 1u].ppi;
}

CustomCompressionPlan BuildCustomCompressionPlan(
    const CustomCompressionSpec& spec,
    std::uint32_t croppedWidth,
    std::uint32_t croppedHeight) noexcept {
    CustomCompressionPlan plan;
    if (croppedWidth < 1u || croppedHeight < 1u ||
        !std::isfinite(spec.width) || !std::isfinite(spec.height) ||
        spec.width < 0.0 || spec.height < 0.0) {
        return plan;
    }

    const bool hasWidth = spec.width > 0.0;
    const bool hasHeight = spec.height > 0.0;
    if (hasWidth != hasHeight) return plan;
    if (!hasWidth) {
        // Size-only compression keeps the current crop at its native dimensions.
        // The encoder may reduce resolution later only when required by the hard
        // byte limit, always preserving this source aspect ratio.
        if (spec.maximumBytes == 0u) return plan;
        plan.width = croppedWidth;
        plan.height = croppedHeight;
        plan.physicalDpi = 0.0;
        plan.requiresUpscale = false;
        plan.valid = true;
        return plan;
    }

    if (spec.unit == CustomCompressionUnit::Pixels) {
        const std::uint32_t requestedWidth = SafeRoundPixels(spec.width);
        const std::uint32_t requestedHeight = SafeRoundPixels(spec.height);
        if (requestedWidth < 1u || requestedHeight < 1u) return {};

        // Pixel dimensions are delivery ceilings, never an instruction to invent
        // pixels. The crop stage has already matched the requested aspect ratio,
        // so scale the requested raster down only when it exceeds the cropped
        // source. A larger requested size therefore keeps the available native
        // crop instead of performing ordinary interpolation upscale.
        const double scale = std::min({1.0,
            static_cast<double>(croppedWidth) / static_cast<double>(requestedWidth),
            static_cast<double>(croppedHeight) / static_cast<double>(requestedHeight)});
        plan.width = SafeRoundPixels(static_cast<double>(requestedWidth) * scale);
        plan.height = SafeRoundPixels(static_cast<double>(requestedHeight) * scale);
        if (plan.width < 1u || plan.height < 1u) return {};
        plan.requiresUpscale = false;
        plan.valid = true;
        return plan;
    }

    const double longSideCm = std::max(spec.width, spec.height);
    const double ppi = RecommendedPrintPpi(longSideCm);
    if (ppi <= 0.0) return plan;
    const double requestedWidth = spec.width / 2.54 * ppi;
    const double requestedHeight = spec.height / 2.54 * ppi;
    if (!std::isfinite(requestedWidth) || !std::isfinite(requestedHeight) ||
        requestedWidth < 1.0 || requestedHeight < 1.0) return plan;

    // cm is a physical delivery specification, not an instruction to invent pixels.
    // Never enlarge beyond the actual cropped source unless a future AI-upscale path
    // explicitly owns that decision.
    const double scale = std::min({1.0,
        static_cast<double>(croppedWidth) / requestedWidth,
        static_cast<double>(croppedHeight) / requestedHeight});
    plan.width = SafeRoundPixels(requestedWidth * scale);
    plan.height = SafeRoundPixels(requestedHeight * scale);
    if (plan.width < 1u || plan.height < 1u) return {};
    plan.physicalDpi = ppi * scale;
    plan.requiresUpscale = false;
    plan.valid = true;
    return plan;
}

double AspectRatioRelativeError(
    std::uint32_t width,
    std::uint32_t height,
    double targetAspect) noexcept {
    if (width == 0u || height == 0u || !std::isfinite(targetAspect) || targetAspect <= 0.0) {
        return std::numeric_limits<double>::infinity();
    }
    const double actual = static_cast<double>(width) / static_cast<double>(height);
    return std::fabs(actual - targetAspect) / targetAspect;
}

bool ReduceDimensionsKeepingAspect(
    std::uint32_t currentWidth,
    std::uint32_t currentHeight,
    double aspectWidthOverHeight,
    double factor,
    std::uint32_t& nextWidth,
    std::uint32_t& nextHeight) noexcept {
    nextWidth = currentWidth;
    nextHeight = currentHeight;
    if ((currentWidth <= 1u && currentHeight <= 1u) ||
        !std::isfinite(aspectWidthOverHeight) || aspectWidthOverHeight <= 0.0 ||
        !std::isfinite(factor) || factor <= 0.0 || factor >= 1.0) {
        return false;
    }

    // Generate both "width anchored" and "height anchored" candidates and choose
    // the one whose integer raster best preserves the requested ratio.
    const auto clampDimension = [](double value, std::uint32_t maximum) -> std::uint32_t {
        if (!std::isfinite(value) || maximum == 0u) return 0u;
        const double rounded = std::floor(value + 0.5);
        return static_cast<std::uint32_t>(
            std::clamp(rounded, 1.0, static_cast<double>(maximum)));
    };

    struct Candidate {
        std::uint32_t width = 0u;
        std::uint32_t height = 0u;
        double error = std::numeric_limits<double>::infinity();
        std::uint64_t area = 0u;
    };
    Candidate best;
    const auto consider = [&](std::uint32_t width, std::uint32_t height) {
        if (width == 0u || height == 0u ||
            (width >= currentWidth && height >= currentHeight)) {
            return;
        }
        const double error = AspectRatioRelativeError(width, height, aspectWidthOverHeight);
        const std::uint64_t area =
            static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
        if (error < best.error - 1e-12 ||
            (std::fabs(error - best.error) <= 1e-12 && area > best.area)) {
            best = Candidate{width, height, error, area};
        }
    };

    const double desiredWidth = std::max(1.0, std::floor(currentWidth * factor));
    const double desiredHeight = std::max(1.0, std::floor(currentHeight * factor));

    const std::uint32_t widthA = clampDimension(desiredWidth, currentWidth);
    const std::uint32_t heightA = clampDimension(
        static_cast<double>(widthA) / aspectWidthOverHeight, currentHeight);
    consider(widthA, heightA);

    const std::uint32_t heightB = clampDimension(desiredHeight, currentHeight);
    const std::uint32_t widthB = clampDimension(
        static_cast<double>(heightB) * aspectWidthOverHeight, currentWidth);
    consider(widthB, heightB);

    // A hard byte limit may require tiny dimensions, but it must never silently
    // turn e.g. 2:3 into 1:1. At normal sizes the rounding error is tiny; below
    // that, stop and report that the user's ratio/size constraints conflict.
    constexpr double kMaximumRelativeAspectError = 0.001; // 0.1%; common ratios remain exact
    if (best.width == 0u || best.height == 0u ||
        !std::isfinite(best.error) || best.error > kMaximumRelativeAspectError) {
        return false;
    }

    nextWidth = best.width;
    nextHeight = best.height;
    return true;
}

namespace {

inline double ChannelAbs(std::uint8_t a, std::uint8_t b) noexcept {
    return std::fabs(static_cast<double>(a) - static_cast<double>(b)) / 255.0;
}

inline double LumaPbgra(const std::uint8_t* pixel) noexcept {
    // BGRA byte order.
    return (0.0722 * pixel[0] + 0.7152 * pixel[1] + 0.2126 * pixel[2]) / 255.0;
}

} // namespace

double VisualDamageScorePbgra(
    const std::uint8_t* reference,
    const std::uint8_t* candidate,
    std::uint32_t width,
    std::uint32_t height) noexcept {
    if (!reference || !candidate || width == 0u || height == 0u) {
        return std::numeric_limits<double>::infinity();
    }

    const std::uint64_t pixelCount64 =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
    if (pixelCount64 == 0u || pixelCount64 > std::numeric_limits<std::size_t>::max()) {
        return std::numeric_limits<double>::infinity();
    }
    const std::size_t pixelCount = static_cast<std::size_t>(pixelCount64);

    double lumaError = 0.0;
    double colorError = 0.0;
    double alphaError = 0.0;
    double edgeError = 0.0;
    double bandingPenalty = 0.0;
    std::uint64_t edgeSamples = 0u;

    for (std::size_t index = 0u; index < pixelCount; ++index) {
        const std::uint8_t* r = reference + index * 4u;
        const std::uint8_t* c = candidate + index * 4u;
        const double lr = LumaPbgra(r);
        const double lc = LumaPbgra(c);
        lumaError += std::fabs(lr - lc);
        colorError += (ChannelAbs(r[0], c[0]) + ChannelAbs(r[1], c[1]) +
                       ChannelAbs(r[2], c[2])) / 3.0;
        alphaError += ChannelAbs(r[3], c[3]);

        const std::uint32_t x = static_cast<std::uint32_t>(index % width);
        const std::uint32_t y = static_cast<std::uint32_t>(index / width);
        if (x + 1u < width) {
            const std::uint8_t* rr = r + 4u;
            const std::uint8_t* cr = c + 4u;
            const double referenceGradient = std::fabs(LumaPbgra(rr) - lr);
            const double candidateGradient = std::fabs(LumaPbgra(cr) - lc);
            edgeError += std::fabs(referenceGradient - candidateGradient);
            if (referenceGradient > 0.015 && candidateGradient < 0.003) {
                bandingPenalty += std::min(1.0, referenceGradient * 8.0);
            }
            ++edgeSamples;
        }
        if (y + 1u < height) {
            const std::uint8_t* rd = r + static_cast<std::size_t>(width) * 4u;
            const std::uint8_t* cd = c + static_cast<std::size_t>(width) * 4u;
            const double referenceGradient = std::fabs(LumaPbgra(rd) - lr);
            const double candidateGradient = std::fabs(LumaPbgra(cd) - lc);
            edgeError += std::fabs(referenceGradient - candidateGradient);
            if (referenceGradient > 0.015 && candidateGradient < 0.003) {
                bandingPenalty += std::min(1.0, referenceGradient * 8.0);
            }
            ++edgeSamples;
        }
    }

    const double pixels = static_cast<double>(pixelCount);
    const double edges = static_cast<double>(std::max<std::uint64_t>(1u, edgeSamples));
    lumaError /= pixels;
    colorError /= pixels;
    alphaError /= pixels;
    edgeError /= edges;
    bandingPenalty /= edges;

    return lumaError * 0.30 +
           colorError * 0.25 +
           edgeError * 0.25 +
           alphaError * 0.15 +
           bandingPenalty * 0.05;
}

CompressionDamageLevel JpegDamageLevel(int quality) noexcept {
    if (quality < 25) return CompressionDamageLevel::Severe;
    if (quality < 50) return CompressionDamageLevel::Noticeable;
    return CompressionDamageLevel::None;
}

CompressionDamageLevel PngPaletteDamageLevel(unsigned int colorCount) noexcept {
    if (colorCount <= 32u) return CompressionDamageLevel::Severe;
    if (colorCount <= 96u) return CompressionDamageLevel::Noticeable;
    return CompressionDamageLevel::None;
}

} // namespace fasticc
