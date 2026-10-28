#pragma once

#include "image_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

namespace fasticc {

constexpr std::uint32_t kMaximumInteractivePreviewEdge = 2560u;

struct PreviewUpgradePlan {
    bool request = false;
    bool fullResolution = false;
    // Zero is the decoder contract for an unbounded/full-resolution request.
    std::uint32_t maximumEdge = 0u;
};

PreviewUpgradePlan ResolvePreviewUpgradePlan(
    std::uint32_t decodedWidth,
    std::uint32_t decodedHeight,
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    float renderScale) noexcept;

std::uint32_t ResolvePreviewProxyEdge(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t viewportPixelWidth,
    std::uint32_t viewportPixelHeight,
    std::uint32_t maximumEdge = kMaximumInteractivePreviewEdge) noexcept;

std::shared_ptr<DecodedImage> BuildPreviewProxy(
    const DecodedImage& source,
    std::uint32_t maximumEdge,
    const std::function<bool()>& shouldCancel = {},
    // Editing proxies require complete Working/sRGB pixels. A display request
    // may retain a display-only fallback without promoting it into srgbPixels;
    // when no display buffer exists, a Working copy is used for identity display.
    bool produceDisplayPixels = false);

// Coordinates are in the immutable workspace input, never in proxy pixels.
struct PreviewRegion {
    std::uint32_t x = 0u, y = 0u, width = 0u, height = 0u;
    bool operator==(const PreviewRegion& other) const noexcept {
        return x == other.x && y == other.y && width == other.width && height == other.height;
    }
};

std::shared_ptr<DecodedImage> BuildPreviewRegionProxy(
    const DecodedImage& source, PreviewRegion region, std::uint32_t maximumEdge,
    const std::function<bool()>& shouldCancel = {});

// Execution-only immutable-input memo. The workspace retains it for one gesture;
// parameter request replacement does not discard already prepared source pixels.
class InteractionPreviewInput {
public:
    InteractionPreviewInput(std::shared_ptr<const DecodedImage> sourceImage,
        PreviewRegion sourceRegion, std::uint32_t edge)
        : source(std::move(sourceImage)), region(sourceRegion), maximumEdge(edge) {}
    std::shared_ptr<const DecodedImage> Resolve(const std::function<bool()>& shouldCancel);
    const std::shared_ptr<const DecodedImage> source;
    const PreviewRegion region;
    const std::uint32_t maximumEdge;
private:
    std::mutex mutex_;
    std::shared_ptr<const DecodedImage> image_;
};


}  // namespace fasticc
