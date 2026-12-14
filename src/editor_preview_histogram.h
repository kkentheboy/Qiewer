#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <string>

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
            if (px[3] == 0u) continue;
            // DecodedImage::srgbPixels is premultiplied BGRA. Recover straight
            // color for visible translucent pixels; never count transparent RGB.
            const auto straight = [alpha = static_cast<unsigned>(px[3])](unsigned value) {
                return std::min(255u, (value * 255u + alpha / 2u) / alpha);
            };
            const auto b = straight(px[0]), g = straight(px[1]), r = straight(px[2]);
            ++result.rgb[0][r]; ++result.rgb[1][g]; ++result.rgb[2][b];
            ++result.count;
            if (std::max({b, g, r}) == 255u) ++result.highlights;
            if (std::max({b, g, r}) == 0u) ++result.shadows;
        }
    }
    return result;
}
inline std::wstring EditorClippingPercent(std::uint32_t count,std::uint32_t total) {
    if (!total) return L"—";
    if (!count) return L"0%";
    const auto tenths=static_cast<std::uint64_t>(std::min(count,total))*1000u/total;
    if (!tenths) return L"<0.1%";
    return std::to_wstring(tenths/10u)+L"."+std::to_wstring(tenths%10u)+L"%";
}
inline bool BuildEditorClippingOverlayBgra(
    const std::vector<unsigned char>& pixels, std::size_t width, std::size_t height,
    bool highlight, bool shadow,
    std::vector<unsigned char>& outBgra, std::size_t& outWidth, std::size_t& outHeight) {
    outBgra.clear();
    outWidth = 0;
    outHeight = 0;
    if ((!highlight && !shadow) || !width || !height || height > pixels.size() / 4u / width) {
        return false;
    }
    const std::size_t step = 1u + (std::max(width, height) - 1u) / 512u;
    outWidth = (width + step - 1u) / step;
    outHeight = (height + step - 1u) / step;
    outBgra.assign(outWidth * outHeight * 4u, 0u);
    for (std::size_t oy = 0; oy < outHeight; ++oy) {
        const std::size_t y = std::min(height - 1u, oy * step + step / 2u);
        for (std::size_t ox = 0; ox < outWidth; ++ox) {
            const std::size_t x = std::min(width - 1u, ox * step + step / 2u);
            const auto* px = pixels.data() + (y * width + x) * 4u;
            if (px[3] == 0u) continue;
            const auto straight = [alpha = static_cast<unsigned>(px[3])](unsigned value) {
                return std::min(255u, (value * 255u + alpha / 2u) / alpha);
            };
            const auto b = straight(px[0]), g = straight(px[1]), r = straight(px[2]);
            auto* dst = outBgra.data() + (oy * outWidth + ox) * 4u;
            if (highlight && std::max({b, g, r}) == 255u) {
                dst[0] = 36u; dst[1] = 36u; dst[2] = 192u; dst[3] = 192u;
            } else if (shadow && std::max({b, g, r}) == 0u) {
                dst[0] = 192u; dst[1] = 96u; dst[2] = 36u; dst[3] = 192u;
            }
        }
    }
    return true;
}
} // namespace fasticc
