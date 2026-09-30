#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

enum class SampleType : std::uint8_t {
    UNorm8,
    UNorm16,
    Float16,
    Float32
};

enum class ChannelLayout : std::uint8_t {
    Gray,
    RGB,
    BGR,
    RGBA,
    BGRA
};

enum class AlphaMode : std::uint8_t {
    None,
    Opaque,
    Straight,
    Premultiplied
};

enum class ColorEncoding : std::uint8_t {
    Unknown,
    SRGB,
    LinearSRGB,
    SceneLinear,
    DisplayEncoded
};

enum class ColorState : std::uint8_t {
    Source,
    Working,
    DisplayPrepared
};

enum class ColorProfileKind : std::uint8_t {
    Unspecified,
    StandardSRGB,
    Embedded,
    ExternalFile,
    Monitor
};

struct ColorProfileRef {
    ColorProfileKind kind = ColorProfileKind::Unspecified;
    // Stable fingerprint/path/name supplied by the owner that actually knows it.
    // Empty is intentionally allowed for legacy DecodedImage, which records only
    // whether an embedded profile was used/rejected and cannot reconstruct identity.
    std::string identity;

    bool HasIdentity() const noexcept { return !identity.empty(); }
};

struct ColorDescriptor {
    ColorState state = ColorState::Source;
    ColorEncoding encoding = ColorEncoding::Unknown;
    ColorProfileRef profile;
};

struct PixelFormat {
    SampleType sampleType = SampleType::UNorm8;
    ChannelLayout layout = ChannelLayout::BGRA;
    AlphaMode alpha = AlphaMode::Premultiplied;

    std::size_t ChannelCount() const noexcept {
        switch (layout) {
            case ChannelLayout::Gray: return 1u;
            case ChannelLayout::RGB:
            case ChannelLayout::BGR: return 3u;
            case ChannelLayout::RGBA:
            case ChannelLayout::BGRA: return 4u;
        }
        return 0u;
    }

    std::size_t BytesPerSample() const noexcept {
        switch (sampleType) {
            case SampleType::UNorm8: return 1u;
            case SampleType::UNorm16:
            case SampleType::Float16: return 2u;
            case SampleType::Float32: return 4u;
        }
        return 0u;
    }

    bool TryBytesPerPixel(std::size_t& value) const noexcept {
        const std::size_t channels = ChannelCount();
        const std::size_t bytesPerSample = BytesPerSample();
        if (channels == 0u || bytesPerSample == 0u ||
            channels > (std::numeric_limits<std::size_t>::max)() / bytesPerSample) {
            value = 0u;
            return false;
        }
        value = channels * bytesPerSample;
        return true;
    }
};

struct SurfaceDimensions {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::size_t rowStrideBytes = 0u;
};

inline bool TryComputeMinimumRowBytes(
    std::uint32_t width,
    const PixelFormat& format,
    std::size_t& value) noexcept {
    std::size_t bytesPerPixel = 0u;
    if (!format.TryBytesPerPixel(bytesPerPixel) ||
        static_cast<std::size_t>(width) > (std::numeric_limits<std::size_t>::max)() / bytesPerPixel) {
        value = 0u;
        return false;
    }
    value = static_cast<std::size_t>(width) * bytesPerPixel;
    return true;
}

inline bool TryComputeRequiredBytes(
    std::size_t rowStrideBytes,
    std::uint32_t height,
    std::size_t& value) noexcept {
    if (height != 0u &&
        rowStrideBytes > (std::numeric_limits<std::size_t>::max)() / static_cast<std::size_t>(height)) {
        value = 0u;
        return false;
    }
    value = rowStrideBytes * static_cast<std::size_t>(height);
    return true;
}

enum class SurfaceBackingKind : std::uint8_t {
    CpuOwned,
    ExternalReadOnly,
    GpuDescriptor,
    SharedDescriptor
};

struct SurfaceResourceDescriptor {
    SurfaceBackingKind kind = SurfaceBackingKind::GpuDescriptor;
    // Opaque owner-defined token only. PR03 does not create GPU/shared authority.
    std::uint64_t resourceToken = 0u;
};

class ImageSurface final {
public:
    static std::shared_ptr<const ImageSurface> CreateOwned(
        SurfaceDimensions dimensions,
        PixelFormat format,
        ColorDescriptor color,
        std::vector<std::uint8_t> bytes) {
        if (!ValidateMemoryBacking(dimensions, format, bytes.size())) return {};
        auto owned = std::make_shared<std::vector<std::uint8_t>>(std::move(bytes));
        const std::uint8_t* data = owned->empty() ? nullptr : owned->data();
        std::shared_ptr<const void> lifetime = owned;
        return std::shared_ptr<const ImageSurface>(new ImageSurface(
            dimensions, format, std::move(color), SurfaceBackingKind::CpuOwned,
            data, owned->size(), std::move(lifetime), {}));
    }

    static std::shared_ptr<const ImageSurface> CreateExternalReadOnly(
        SurfaceDimensions dimensions,
        PixelFormat format,
        ColorDescriptor color,
        const std::uint8_t* data,
        std::size_t byteSize,
        std::shared_ptr<const void> lifetime) {
        if (!ValidateMemoryBacking(dimensions, format, byteSize)) return {};
        if (byteSize != 0u && (!data || !lifetime)) return {};
        return std::shared_ptr<const ImageSurface>(new ImageSurface(
            dimensions, format, std::move(color), SurfaceBackingKind::ExternalReadOnly,
            data, byteSize, std::move(lifetime), {}));
    }

    static std::shared_ptr<const ImageSurface> CreateResourceDescriptor(
        SurfaceDimensions dimensions,
        PixelFormat format,
        ColorDescriptor color,
        SurfaceResourceDescriptor resource) {
        if (dimensions.width == 0u || dimensions.height == 0u ||
            (resource.kind != SurfaceBackingKind::GpuDescriptor &&
             resource.kind != SurfaceBackingKind::SharedDescriptor)) {
            return {};
        }
        return std::shared_ptr<const ImageSurface>(new ImageSurface(
            dimensions, format, std::move(color), resource.kind,
            nullptr, 0u, {}, resource));
    }

    const SurfaceDimensions& Dimensions() const noexcept { return dimensions_; }
    const PixelFormat& Format() const noexcept { return format_; }
    const ColorDescriptor& Color() const noexcept { return color_; }
    SurfaceBackingKind BackingKind() const noexcept { return backingKind_; }
    const std::uint8_t* Data() const noexcept { return data_; }
    std::size_t ByteSize() const noexcept { return byteSize_; }
    const SurfaceResourceDescriptor& ResourceDescriptor() const noexcept { return resource_; }

private:
    static bool ValidateMemoryBacking(
        const SurfaceDimensions& dimensions,
        const PixelFormat& format,
        std::size_t byteSize) noexcept {
        if (dimensions.width == 0u || dimensions.height == 0u) {
            return dimensions.width == 0u && dimensions.height == 0u &&
                dimensions.rowStrideBytes == 0u && byteSize == 0u;
        }
        std::size_t minimumRowBytes = 0u;
        std::size_t requiredBytes = 0u;
        return TryComputeMinimumRowBytes(dimensions.width, format, minimumRowBytes) &&
            dimensions.rowStrideBytes >= minimumRowBytes &&
            TryComputeRequiredBytes(dimensions.rowStrideBytes, dimensions.height, requiredBytes) &&
            byteSize >= requiredBytes;
    }

    ImageSurface(
        SurfaceDimensions dimensions,
        PixelFormat format,
        ColorDescriptor color,
        SurfaceBackingKind backingKind,
        const std::uint8_t* data,
        std::size_t byteSize,
        std::shared_ptr<const void> lifetime,
        SurfaceResourceDescriptor resource)
        : dimensions_(dimensions),
          format_(format),
          color_(std::move(color)),
          backingKind_(backingKind),
          data_(data),
          byteSize_(byteSize),
          lifetime_(std::move(lifetime)),
          resource_(resource) {}

    SurfaceDimensions dimensions_{};
    PixelFormat format_{};
    ColorDescriptor color_{};
    SurfaceBackingKind backingKind_ = SurfaceBackingKind::CpuOwned;
    const std::uint8_t* data_ = nullptr;
    std::size_t byteSize_ = 0u;
    std::shared_ptr<const void> lifetime_;
    SurfaceResourceDescriptor resource_{};
};

struct SurfaceRect {
    std::uint32_t x = 0u;
    std::uint32_t y = 0u;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

class SurfaceView final {
public:
    static std::shared_ptr<const SurfaceView> Create(
        std::shared_ptr<const ImageSurface> surface,
        SurfaceRect rect,
        std::uint32_t resolutionLevel = 0u) {
        if (!surface || rect.width == 0u || rect.height == 0u) return {};
        const auto& dimensions = surface->Dimensions();
        if (rect.x > dimensions.width || rect.y > dimensions.height ||
            rect.width > dimensions.width - rect.x ||
            rect.height > dimensions.height - rect.y) {
            return {};
        }
        return std::shared_ptr<const SurfaceView>(new SurfaceView(
            std::move(surface), rect, resolutionLevel));
    }

    const std::shared_ptr<const ImageSurface>& Surface() const noexcept { return surface_; }
    const SurfaceRect& Rect() const noexcept { return rect_; }
    std::uint32_t ResolutionLevel() const noexcept { return resolutionLevel_; }

private:
    SurfaceView(std::shared_ptr<const ImageSurface> surface, SurfaceRect rect, std::uint32_t resolutionLevel)
        : surface_(std::move(surface)), rect_(rect), resolutionLevel_(resolutionLevel) {}

    std::shared_ptr<const ImageSurface> surface_;
    SurfaceRect rect_{};
    std::uint32_t resolutionLevel_ = 0u;
};

class GenerationTag final {
public:
    constexpr GenerationTag() noexcept = default;
    explicit constexpr GenerationTag(std::uint64_t value) noexcept : value_(value) {}
    constexpr std::uint64_t Value() const noexcept { return value_; }

private:
    std::uint64_t value_ = 0u;
};

}  // namespace fasticc
