#include "tiled_presentation_layout.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <vector>

int main() {
    using fasticc::BuildTiledPresentationLayout;

    {
        const auto tiles = BuildTiledPresentationLayout(12000u, 6752u, 8192u);
        assert(tiles.size() == 6u);
        std::uint64_t covered = 0u;
        for (const auto& tile : tiles) {
            assert(tile.width > 0u && tile.height > 0u);
            assert(tile.width <= 4096u && tile.height <= 4096u);
            assert(tile.x + tile.width <= 12000u);
            assert(tile.y + tile.height <= 6752u);
            assert(tile.uploadX <= tile.x && tile.uploadY <= tile.y);
            assert(tile.uploadWidth <= 8192u && tile.uploadHeight <= 8192u);
            assert(tile.sourceOffsetX + tile.width <= tile.uploadWidth);
            assert(tile.sourceOffsetY + tile.height <= tile.uploadHeight);
            covered += static_cast<std::uint64_t>(tile.width) * tile.height;
        }
        assert(covered == 12000ull * 6752ull);
        // Interior tiles carry a gutter so linear filtering cannot sample a
        // transparent tile edge and create visible seams.
        assert(std::any_of(tiles.begin(), tiles.end(), [](const auto& tile) {
            return tile.sourceOffsetX != 0u || tile.sourceOffsetY != 0u ||
                tile.uploadWidth != tile.width || tile.uploadHeight != tile.height;
        }));
    }

    {
        const auto tiles = BuildTiledPresentationLayout(16795u, 4279u, 16384u);
        assert(!tiles.empty());
        assert(tiles.size() == 10u);
        std::uint64_t covered = 0u;
        for (const auto& tile : tiles) {
            assert(tile.uploadWidth <= 16384u && tile.uploadHeight <= 16384u);
            covered += static_cast<std::uint64_t>(tile.width) * tile.height;
        }
        assert(covered == 16795ull * 4279ull);
    }

    {
        const auto tiles = BuildTiledPresentationLayout(17000u, 4522u, 16384u,
            fasticc::kCooperativeQualityTileEdge);
        if (tiles.empty()) return 1;
        std::uint64_t covered = 0u;
        for (const auto& tile : tiles) {
            const auto uploadBytes = static_cast<std::uint64_t>(tile.uploadWidth) * tile.uploadHeight * 4u;
            if (uploadBytes > 8u * 1024u * 1024u ||
                tile.sourceOffsetX + tile.width > tile.uploadWidth ||
                tile.sourceOffsetY + tile.height > tile.uploadHeight) return 1;
            covered += static_cast<std::uint64_t>(tile.width) * tile.height;
        }
        if (covered != 17000ull * 4522ull) return 1;
    }

    {
        const auto tiles = BuildTiledPresentationLayout(9000u, 9000u, 2048u);
        assert(!tiles.empty());
        assert(std::all_of(tiles.begin(), tiles.end(), [](const auto& tile) {
            return tile.uploadWidth <= 2048u && tile.uploadHeight <= 2048u;
        }));
        std::uint64_t covered = 0u;
        for (const auto& tile : tiles) covered += static_cast<std::uint64_t>(tile.width) * tile.height;
        assert(covered == 9000ull * 9000ull);
    }

    // Verify kTileGutter = 2u interior gutters and safe 1px remainder edge clamping.
    {
        const auto tiles = BuildTiledPresentationLayout(1025u, 1025u, 4096u, 1024u);
        assert(tiles.size() == 4u);
        assert(tiles[0].sourceOffsetX == 0u && tiles[0].sourceOffsetY == 0u);
        assert(tiles[0].uploadWidth == 1024u + 1u); // only 1px remains to the right
        assert(tiles[1].x == 1024u && tiles[1].width == 1u);
        assert(tiles[1].sourceOffsetX == fasticc::kTileGutter);
        assert(tiles[1].uploadWidth == 1u + fasticc::kTileGutter);
        assert(tiles[3].sourceOffsetX == fasticc::kTileGutter);
        assert(tiles[3].sourceOffsetY == fasticc::kTileGutter);
    }

    assert(BuildTiledPresentationLayout(0u, 100u, 4096u).empty());
    assert(BuildTiledPresentationLayout(100u, 0u, 4096u).empty());
    assert(BuildTiledPresentationLayout(100u, 100u, 0u).empty());
    return 0;
}
