#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace fasticc {

enum class SplitOrientation : std::uint8_t {
    Horizontal,
    Vertical
};

enum class SplitBoundaryType : std::uint8_t {
    DirectCut,
    SeparatorBand
};

enum class SplitLayoutKind : std::uint8_t {
    LongImage,
    WideImage,
    Grid
};

struct SplitBoundary {
    SplitOrientation orientation = SplitOrientation::Horizontal;
    SplitBoundaryType type = SplitBoundaryType::DirectCut;
    int start = 0;
    int end = 0;

    int Center() const noexcept { return start + (end - start) / 2; }
};

struct SplitRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int Width() const noexcept { return std::max(0, right - left); }
    int Height() const noexcept { return std::max(0, bottom - top); }
};

struct SplitDetectionResult {
    SplitLayoutKind kind = SplitLayoutKind::LongImage;
    int rows = 0;
    int cols = 0;
    float confidence = 0.0f;
    std::uint32_t sourceWidth = 0;
    std::uint32_t sourceHeight = 0;
    std::vector<SplitBoundary> boundaries;
};

struct SplitImageView {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride = 0;
    const std::uint8_t* bgra = nullptr;

    bool Valid() const noexcept {
        return width > 1u && height > 1u && stride >= width * 4u && bgra != nullptr;
    }
};

inline bool SameSplitBoundary(const SplitBoundary& a, const SplitBoundary& b) noexcept {
    return a.orientation == b.orientation && a.type == b.type && a.start == b.start && a.end == b.end;
}

}  // namespace fasticc
