#pragma once
#include <cstdint>
namespace qiewer::psdedit {
struct PreviewLayerBounds {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;
};
inline bool PreviewLayerBoundsOverlap(
    const PreviewLayerBounds& a, const PreviewLayerBounds& b) noexcept {
    return a.left < a.right && a.top < a.bottom &&
        b.left < b.right && b.top < b.bottom &&
        a.left < b.right && a.right > b.left &&
        a.top < b.bottom && a.bottom > b.top;
}
} // namespace qiewer::psdedit
