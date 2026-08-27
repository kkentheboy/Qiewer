#pragma once

#include <cstddef>
#include <cstdint>

namespace fasticc {

enum class CustomCompressionUnit {
    Pixels,
    Centimeters
};

struct CustomCompressionSpec {
    double width = 0.0;
    double height = 0.0;
    CustomCompressionUnit unit = CustomCompressionUnit::Pixels;
    std::uint64_t maximumBytes = 0u; // 0 = no hard size limit
};

struct CustomCompressionPlan {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    double physicalDpi = 0.0; // only meaningful for cm mode
    bool requiresUpscale = false; // compatibility flag; current planner never enlarges source pixels
    bool valid = false;
};

enum class CompressionDamageLevel {
    None,
    Noticeable,
    Severe
};

// Background-only print-resolution heuristic. UI intentionally never exposes PPI.
double RecommendedPrintPpi(double longSideCentimeters) noexcept;

CustomCompressionPlan BuildCustomCompressionPlan(
    const CustomCompressionSpec& spec,
    std::uint32_t croppedWidth,
    std::uint32_t croppedHeight) noexcept;

// cm mode may reduce pixel dimensions to meet a hard byte limit. px mode never calls this.
bool ReduceDimensionsKeepingAspect(
    std::uint32_t currentWidth,
    std::uint32_t currentHeight,
    double aspectWidthOverHeight,
    double factor,
    std::uint32_t& nextWidth,
    std::uint32_t& nextHeight) noexcept;

CompressionDamageLevel JpegDamageLevel(int quality) noexcept;
CompressionDamageLevel PngPaletteDamageLevel(unsigned int colorCount) noexcept;

// Relative aspect error used by the cm hard-size search. This deliberately stops
// before integer raster dimensions would visibly violate the requested ratio.
double AspectRatioRelativeError(
    std::uint32_t width,
    std::uint32_t height,
    double targetAspect) noexcept;

// Lightweight perceptual metric for shortlisted compression candidates.
// Buffers are 32-bit premultiplied BGRA and have identical dimensions.
// 0.0 means pixel-identical; larger values mean more visible damage.
double VisualDamageScorePbgra(
    const std::uint8_t* reference,
    const std::uint8_t* candidate,
    std::uint32_t width,
    std::uint32_t height) noexcept;

} // namespace fasticc
