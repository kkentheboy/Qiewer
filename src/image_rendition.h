#pragma once

#include "image_surface.h"

#include <cstdint>
#include <memory>

namespace fasticc {

enum class ImageRenditionQuality : std::uint8_t {
    Preview,
    Full
};

enum class RawPreviewAuthority : std::uint8_t {
    Unknown,
    LegacyShell,
    ValidatedEmbedded,
    ValidatedLibRaw
};

inline const wchar_t* RawPreviewAuthorityName(RawPreviewAuthority authority) noexcept {
    switch (authority) {
        case RawPreviewAuthority::LegacyShell: return L"LegacyShell";
        case RawPreviewAuthority::ValidatedEmbedded: return L"ValidatedEmbedded";
        case RawPreviewAuthority::ValidatedLibRaw: return L"ValidatedLibRaw";
        case RawPreviewAuthority::Unknown:
        default:
            return L"Unknown";
    }
}

struct ImageRenditionProvenance {
    bool fromRawPreview = false;
    RawPreviewAuthority rawPreviewAuthority = RawPreviewAuthority::Unknown;
    bool fromPsdPreview = false;
    bool sequenceProxy = false;
    bool displayProxy = false;
    bool animationSource = false;
};

struct ImageRendition {
    SurfaceDimensions sourceDimensions{};
    SurfaceDimensions decodedDimensions{};
    SurfaceDimensions outputDimensions{};
    std::uint32_t maximumDecodedEdge = 0u;
    ImageRenditionQuality quality = ImageRenditionQuality::Full;
    ImageRenditionProvenance provenance{};
    bool editPreview = false;
    std::uint64_t recipeRevision = 0u;
    GenerationTag generation{};

    // Source profile identity is rendition metadata because legacy DecodedImage
    // no longer carries source pixels. Working/display surfaces each carry the
    // color state and effective profile for their actual bytes.
    ColorProfileRef sourceProfile{};
    bool usedEmbeddedIcc = false;
    bool ignoredBrokenIcc = false;

    std::shared_ptr<const ImageSurface> workingSurface;
    std::shared_ptr<const ImageSurface> displayPreparedSurface;
};

}  // namespace fasticc
