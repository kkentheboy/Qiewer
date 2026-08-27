#pragma once

#include "image_types.h"

#include <cstdint>

namespace fasticc {

enum class PngAlphaKind : std::uint8_t {
    Opaque,
    Binary,
    SparseSemiTransparent,
    ExtensiveSemiTransparent
};

struct PngPerceptualStats {
    PngAlphaKind alphaKind = PngAlphaKind::Opaque;
    bool smoothGradientRisk = false;
    bool highTexture = false;
    bool simpleColorImage = false;
    bool changed = false;
    int quality = 100;
    int baseLumaStep = 1;
    int baseChromaStep = 1;
};

// Applies Qiewer's perceptual PNG quality policy to an 8-bit PBGRA sRGB raster.
// The raster dimensions and alpha values are preserved exactly. Quality 100 is
// pixel-identical. Lossy qualities quantize visible straight-alpha RGB while
// keeping alpha at 8 bit, then repremultiply for the viewer/encoder pipeline.
bool ApplyPngPerceptualQuantization(
    const DecodedImage& source,
    int quality,
    DecodedImage& output,
    PngPerceptualStats* stats = nullptr) noexcept;

} // namespace fasticc
