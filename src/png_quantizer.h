#pragma once

#include <cstdint>
#include <vector>

namespace fasticc {

struct PngIndexedImage {
    // WICColor-compatible ARGB entries: 0xAARRGGBB.
    std::vector<std::uint32_t> paletteArgb;
    std::vector<std::uint8_t> indices;
};

struct PngQuantizationLevel {
    unsigned int maximumColors = 0u;
    std::vector<std::uint32_t> paletteArgb;
    // Maps the single high-detail base palette to this level. Keeping only one
    // byte per source pixel lets all 256..2-color candidates share one expensive
    // histogram/median-cut pass instead of rescanning a large PNG for every size.
    std::vector<std::uint8_t> baseIndexToLevelIndex;
};

struct PngQuantizationPlan {
    std::vector<std::uint8_t> baseIndices;
    std::vector<PngQuantizationLevel> levels;
};

// Builds all requested indexed RGBA palette levels in one pass. Alpha is a real
// fourth component; semi-transparent edges retain multiple alpha levels instead
// of being collapsed to opaque RGB plus one transparent entry.
bool BuildPbgraQuantizationPlan(
    const std::uint8_t* pbgra,
    unsigned int width,
    unsigned int height,
    const std::vector<unsigned int>& requestedColors,
    PngQuantizationPlan& output);

// Materializes one requested level from a shared plan. This is intentionally
// cheap: it maps the one-byte base index plane through a <=256-entry table.
bool MaterializePbgraQuantizationLevel(
    const PngQuantizationPlan& plan,
    unsigned int maximumColors,
    PngIndexedImage& output);

// Convenience wrapper for callers/tests that need only one palette level.
bool QuantizePbgraToIndexed(
    const std::uint8_t* pbgra,
    unsigned int width,
    unsigned int height,
    unsigned int maximumColors,
    PngIndexedImage& output);

}  // namespace fasticc
