#pragma once

#include "image_types.h"

#include <cstdint>
#include <functional>
#include <memory>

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
    bool produceDisplayPixels = false);


}  // namespace fasticc
