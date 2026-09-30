#pragma once

#include <cstdint>

namespace qiewer::raw {

struct RawOrientedDimensions {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

struct RawSourceCoordinate {
    std::uint32_t x = 0u;
    std::uint32_t y = 0u;
};

inline std::uint32_t NormalizeRawOrientation(std::uint32_t orientation) noexcept {
    return orientation >= 1u && orientation <= 8u ? orientation : 1u;
}

inline RawOrientedDimensions OrientedRawDimensions(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t orientation) noexcept {
    orientation = NormalizeRawOrientation(orientation);
    if (orientation >= 5u && orientation <= 8u) return {height, width};
    return {width, height};
}

inline RawSourceCoordinate MapOrientedRawPixelToSource(
    std::uint32_t outputX,
    std::uint32_t outputY,
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t orientation) noexcept {
    orientation = NormalizeRawOrientation(orientation);
    switch (orientation) {
        case 2u: return {sourceWidth - 1u - outputX, outputY};
        case 3u: return {sourceWidth - 1u - outputX, sourceHeight - 1u - outputY};
        case 4u: return {outputX, sourceHeight - 1u - outputY};
        case 5u: return {outputY, outputX};
        case 6u: return {outputY, sourceHeight - 1u - outputX};
        case 7u: return {sourceWidth - 1u - outputY, sourceHeight - 1u - outputX};
        case 8u: return {sourceWidth - 1u - outputY, outputX};
        default: return {outputX, outputY};
    }
}

}  // namespace qiewer::raw
