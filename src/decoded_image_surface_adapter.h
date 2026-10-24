#pragma once

#include "image_rendition.h"
#include "image_types.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace fasticc {

struct DecodedImageAdapterContext {
    // Pass exact identity when the caller still has it. Legacy DecodedImage
    // alone cannot reconstruct the identity of an embedded/monitor profile.
    ColorProfileRef embeddedSourceProfile{};
    ColorProfileRef displayProfile{};
    GenerationTag generation{};
};

struct DecodedImageAdapterResult {
    bool ok = false;
    ImageRendition rendition{};
};

inline SurfaceDimensions MakeLegacySurfaceDimensions(
    std::uint32_t width,
    std::uint32_t height) noexcept {
    SurfaceDimensions dimensions{};
    dimensions.width = width;
    dimensions.height = height;
    std::size_t rowBytes = 0u;
    const PixelFormat format{SampleType::UNorm8, ChannelLayout::BGRA, AlphaMode::Premultiplied};
    if (TryComputeMinimumRowBytes(width, format, rowBytes)) {
        dimensions.rowStrideBytes = rowBytes;
    }
    return dimensions;
}

inline ColorProfileRef ResolveLegacySourceProfile(
    const DecodedImage& image,
    const DecodedImageAdapterContext& context) {
    if (image.usedEmbeddedIcc) {
        if (context.embeddedSourceProfile.kind != ColorProfileKind::Unspecified) {
            return context.embeddedSourceProfile;
        }
        // Preserve the fact that an embedded profile was applied without
        // inventing an identity that DecodedImage never stored.
        return {ColorProfileKind::Embedded, {}};
    }
    return {ColorProfileKind::StandardSRGB, "sRGB"};
}

inline DecodedImageAdapterResult AdaptDecodedImageToRendition(
    const DecodedImage& image,
    const DecodedImageAdapterContext& context = {}) {
    DecodedImageAdapterResult result{};
    ImageRendition& rendition = result.rendition;

    const std::uint32_t decodedWidth = static_cast<std::uint32_t>(image.width);
    const std::uint32_t decodedHeight = static_cast<std::uint32_t>(image.height);
    rendition.decodedDimensions = MakeLegacySurfaceDimensions(decodedWidth, decodedHeight);

    const std::uint32_t sourceWidth = image.sourceWidth != 0u
        ? static_cast<std::uint32_t>(image.sourceWidth) : decodedWidth;
    const std::uint32_t sourceHeight = image.sourceHeight != 0u
        ? static_cast<std::uint32_t>(image.sourceHeight) : decodedHeight;
    rendition.sourceDimensions = {sourceWidth, sourceHeight, 0u};

    const std::uint32_t outputWidth = image.outputWidth != 0u
        ? static_cast<std::uint32_t>(image.outputWidth) : decodedWidth;
    const std::uint32_t outputHeight = image.outputHeight != 0u
        ? static_cast<std::uint32_t>(image.outputHeight) : decodedHeight;
    rendition.outputDimensions = {outputWidth, outputHeight, 0u};

    rendition.maximumDecodedEdge = static_cast<std::uint32_t>(image.maximumDecodedEdge);
    rendition.provenance.fromRawPreview = image.fromRawPreview;
    rendition.provenance.fromPsdPreview = image.fromPsdPreview;
    rendition.provenance.sequenceProxy = image.sequenceProxy;
    rendition.provenance.displayProxy = image.displayProxy;
    rendition.provenance.animationSource = image.animationSource;
    rendition.editPreview = image.editPreview;
    rendition.recipeRevision = image.recipeRevision;
    rendition.generation = context.generation;
    rendition.usedEmbeddedIcc = image.usedEmbeddedIcc;
    rendition.ignoredBrokenIcc = image.ignoredBrokenIcc;
    rendition.sourceProfile = ResolveLegacySourceProfile(image, context);

    const bool preview = image.maximumDecodedEdge != 0u || image.fromRawPreview ||
        image.fromPsdPreview || image.sequenceProxy || image.displayProxy;
    rendition.quality = preview ? ImageRenditionQuality::Preview : ImageRenditionQuality::Full;

    if (decodedWidth == 0u || decodedHeight == 0u) {
        result.ok = image.srgbPixels.empty() && image.displayPixels.empty();
        return result;
    }

    const PixelFormat legacyFormat{
        SampleType::UNorm8, ChannelLayout::BGRA, AlphaMode::Premultiplied};

    if (!image.srgbPixels.empty()) {
        ColorDescriptor workingColor{};
        workingColor.state = ColorState::Working;
        workingColor.encoding = ColorEncoding::SRGB;
        workingColor.profile = {ColorProfileKind::StandardSRGB, "sRGB"};
        rendition.workingSurface = ImageSurface::CreateOwned(
            rendition.decodedDimensions, legacyFormat, std::move(workingColor),
            std::vector<std::uint8_t>(image.srgbPixels.begin(), image.srgbPixels.end()));
        if (!rendition.workingSurface) return result;
    }

    if (!image.displayPixels.empty()) {
        ColorDescriptor displayColor = image.displayColor;
        if (displayColor.state != ColorState::DisplayPrepared) {
            displayColor.state = ColorState::DisplayPrepared;
            displayColor.encoding = ColorEncoding::DisplayEncoded;
            displayColor.profile = context.displayProfile;
        }
        rendition.displayPreparedSurface = ImageSurface::CreateOwned(
            rendition.decodedDimensions, legacyFormat, std::move(displayColor),
            std::vector<std::uint8_t>(image.displayPixels.begin(), image.displayPixels.end()));
        if (!rendition.displayPreparedSurface) return result;
    } else if (rendition.workingSurface &&
        image.displayColor.state == ColorState::DisplayPrepared &&
        image.displayColor.encoding == ColorEncoding::SRGB &&
        image.displayColor.profile.kind == ColorProfileKind::StandardSRGB) {
        // The immutable working surface already owns the same identity-display
        // bytes. Retain its lifetime without copying a second full pixel array.
        rendition.displayPreparedSurface = ImageSurface::CreateExternalReadOnly(
            rendition.decodedDimensions, legacyFormat, image.displayColor,
            rendition.workingSurface->Data(), rendition.workingSurface->ByteSize(),
            rendition.workingSurface);
        if (!rendition.displayPreparedSurface) return result;
    }

    result.ok = true;
    return result;
}

}  // namespace fasticc
