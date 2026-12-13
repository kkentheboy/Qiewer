#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace fasticc {
struct EditorPreviewHistogram {
    std::array<std::array<std::uint32_t, 256>, 3> rgb{};
    std::uint32_t count = 0, highlights = 0, shadows = 0;
};
// Bounded sampling of the existing sRGB BGRA preview, never a source decode.
inline EditorPreviewHistogram SampleEditorPreviewHistogram(
    const std::vector<unsigned char>& pixels, std::size_t width, std::size_t height) {
    EditorPreviewHistogram result;
    if (!width || !height || height > pixels.size() / 4u / width) return result;
    const auto dx = 1u + (width - 1u) / 128u, dy = 1u + (height - 1u) / 128u;
    for (std::size_t y = dy / 2; y < height; y += dy) {
        for (std::size_t x = dx / 2; x < width; x += dx) {
            const auto* px = pixels.data() + (y * width + x) * 4u;
            if (px[3] != 255u) continue;
            ++result.rgb[0][px[2]]; ++result.rgb[1][px[1]]; ++result.rgb[2][px[0]];
            ++result.count;
            if (std::max({px[0], px[1], px[2]}) == 255u) ++result.highlights;
            if (std::max({px[0], px[1], px[2]}) == 0u) ++result.shadows;
        }
    }
    return result;
}
} // namespace fasticc
