#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace fasticc {

// A cooperative quality upload includes a source gutter on each interior
// edge so bilinear and 4x4 bicubic filtering across tile seams sample real
// neighbouring pixels instead of transparent bitmap edges. Keep a single PBGRA
// tile well below the existing 8 MiB cooperative quality-copy limit.
inline constexpr std::uint32_t kCooperativeQualityTileEdge = 1024u;
inline constexpr std::uint32_t kTileGutter = 2u;

struct TiledPresentationTile {
    // Logical full-image rectangle represented by this tile.
    std::uint32_t x = 0u;
    std::uint32_t y = 0u;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;

    // Uploaded bitmap rectangle. A source gutter is retained where possible so
    // high-quality filtering at tile boundaries samples neighbouring source pixels
    // instead of transparent bitmap edges.
    std::uint32_t uploadX = 0u;
    std::uint32_t uploadY = 0u;
    std::uint32_t uploadWidth = 0u;
    std::uint32_t uploadHeight = 0u;
    std::uint32_t sourceOffsetX = 0u;
    std::uint32_t sourceOffsetY = 0u;
};

inline std::vector<TiledPresentationTile> BuildTiledPresentationLayout(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t maximumDimension,
    std::uint32_t preferredTileEdge = 4096u) {
    std::vector<TiledPresentationTile> tiles;
    if (width == 0u || height == 0u || maximumDimension == 0u) return tiles;

    const std::uint32_t gutter = maximumDimension >= kTileGutter * 2u + 1u
        ? kTileGutter
        : (maximumDimension >= 3u ? 1u : 0u);
    const std::uint32_t maximumCoreEdge = maximumDimension - gutter * 2u;
    const std::uint32_t edge = std::max<std::uint32_t>(
        1u, std::min(maximumCoreEdge, std::max<std::uint32_t>(1u, preferredTileEdge)));

    for (std::uint32_t y = 0u; y < height;) {
        const std::uint32_t tileHeight = std::min(edge, height - y);
        for (std::uint32_t x = 0u; x < width;) {
            const std::uint32_t tileWidth = std::min(edge, width - x);
            const std::uint32_t leftGutter = std::min(gutter, x);
            const std::uint32_t topGutter = std::min(gutter, y);
            const std::uint32_t rightGutter = std::min(gutter, width - (x + tileWidth));
            const std::uint32_t bottomGutter = std::min(gutter, height - (y + tileHeight));

            TiledPresentationTile tile{};
            tile.x = x;
            tile.y = y;
            tile.width = tileWidth;
            tile.height = tileHeight;
            tile.uploadX = x - leftGutter;
            tile.uploadY = y - topGutter;
            tile.uploadWidth = tileWidth + leftGutter + rightGutter;
            tile.uploadHeight = tileHeight + topGutter + bottomGutter;
            tile.sourceOffsetX = leftGutter;
            tile.sourceOffsetY = topGutter;
            tiles.push_back(tile);
            x += tileWidth;
        }
        y += tileHeight;
    }
    return tiles;
}

} // namespace fasticc
