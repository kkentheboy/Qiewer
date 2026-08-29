#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::raw {

struct RawMetadata {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t topMargin = 0;
    std::uint32_t leftMargin = 0;
    std::uint32_t cfaFilters = 0;
    std::array<float, 4> blackLevel{{0.0f, 0.0f, 0.0f, 0.0f}};
    float whiteLevel = 0.0f;
    std::array<float, 4> cameraWhiteBalance{{1.0f, 1.0f, 1.0f, 1.0f}};
    std::array<float, 12> cameraToWorking{{1.0f, 0.0f, 0.0f, 0.0f,
                                           0.0f, 1.0f, 0.0f, 0.0f,
                                           0.0f, 0.0f, 1.0f, 0.0f}};
};

struct RawFrame {
    RawMetadata metadata;
    std::vector<std::uint16_t> samples;
};

struct RawCoreMetrics {
    std::uint64_t clippedSamples = 0;
    std::uint64_t recoveredSamples = 0;
    std::size_t workingBytes = 0;
};

struct RawCoreResult {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> linearWorkingRgb;
    RawCoreMetrics metrics;
};

enum class RawCoreStatus {
    Ok,
    Unsupported,
    InvalidInput,
};

int CfaChannelAt(const RawMetadata& metadata, std::uint32_t row, std::uint32_t col) noexcept;
RawCoreStatus ProcessReference(const RawFrame& frame, RawCoreResult* result, std::string* error);

// PR05 diagnostic encoder. This intentionally has no auto-bright and uses the
// standard sRGB transfer so Shadow comparisons remain stable and reproducible.
void EncodeLinearWorkingToSrgb8(const RawCoreResult& result, std::vector<std::uint8_t>* rgb8);

// PR06 compatibility adapter for the existing Viewer bitmap contract. RawCore
// remains scene/working-linear internally; this function applies deterministic
// display scaling and a LibRaw/dcraw-compatible transfer only at the legacy
// 8-bit boundary.
void EncodeLinearWorkingToLegacyRgb8(const RawCoreResult& result, std::vector<std::uint8_t>* rgb8);

}  // namespace qiewer::raw
