#pragma once

#include "image_surface.h"
#include "raw_core/raw_core.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace fasticc::rawcore {

inline std::shared_ptr<const ImageSurface> CreateLinearWorkingSurface(
    std::shared_ptr<const qiewer::raw::RawCoreResult> owner) {
    if (!owner || owner->width == 0u || owner->height == 0u) return {};
    const std::size_t pixels = static_cast<std::size_t>(owner->width) * owner->height;
    if (pixels == 0u || owner->linearWorkingRgb.size() != pixels * 3u) return {};

    PixelFormat format{};
    format.sampleType = SampleType::Float32;
    format.layout = ChannelLayout::RGB;
    format.alpha = AlphaMode::None;
    std::size_t bytesPerPixel = 0u;
    if (!format.TryBytesPerPixel(bytesPerPixel)) return {};

    SurfaceDimensions dimensions{};
    dimensions.width = owner->width;
    dimensions.height = owner->height;
    dimensions.rowStrideBytes = static_cast<std::size_t>(owner->width) * bytesPerPixel;
    ColorDescriptor color{};
    color.state = ColorState::Working;
    color.encoding = ColorEncoding::SceneLinear;
    color.profile.kind = ColorProfileKind::Unspecified;

    if (owner->linearWorkingRgb.size() > (std::numeric_limits<std::size_t>::max)() / sizeof(float)) return {};
    const auto* data = reinterpret_cast<const std::uint8_t*>(owner->linearWorkingRgb.data());
    std::shared_ptr<const void> lifetime = owner;
    return ImageSurface::CreateExternalReadOnly(
        dimensions, format, std::move(color), data,
        owner->linearWorkingRgb.size() * sizeof(float), std::move(lifetime));
}

inline bool EncodeLinearWorkingSurfaceToLegacyRgb8(
    const ImageSurface& surface,
    std::vector<std::uint8_t>* rgb8) {
    if (!rgb8) return false;
    const auto& format = surface.Format();
    const auto& dimensions = surface.Dimensions();
    const auto& color = surface.Color();
    const std::size_t packedRowBytes = static_cast<std::size_t>(dimensions.width) * 3u * sizeof(float);
    const std::size_t valueCount = static_cast<std::size_t>(dimensions.width) * dimensions.height * 3u;
    if (format.sampleType != SampleType::Float32 || format.layout != ChannelLayout::RGB ||
        format.alpha != AlphaMode::None || color.state != ColorState::Working ||
        color.encoding != ColorEncoding::SceneLinear || dimensions.rowStrideBytes != packedRowBytes ||
        valueCount > (std::numeric_limits<std::size_t>::max)() / sizeof(float) ||
        surface.ByteSize() < valueCount * sizeof(float) || !surface.Data()) {
        rgb8->clear();
        return false;
    }
    qiewer::raw::EncodeLinearWorkingToLegacyRgb8(
        dimensions.width, dimensions.height,
        reinterpret_cast<const float*>(surface.Data()), valueCount, rgb8);
    return rgb8->size() == valueCount;
}

}  // namespace fasticc::rawcore
