#pragma once

#include "image_types.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace fasticc {

// Shared high-quality raster scaling used by the Crop + Scale workflow and
// full-resolution recipe replay.  The UI currently exposes enlargement only,
// but the implementation accepts any positive factor so the recipe layer stays
// format-agnostic.
struct ImageScaleOptions {
    std::size_t maximumOutputPixels = 256000000u;
    unsigned int maximumDimension = 65500u;
    bool lightDering = true;
    float sharpenAmount = 0.60f;
    int sharpenThreshold = 2;
    bool produceDisplayPixels = true;
};

bool CanScaleImage(
    unsigned int width,
    unsigned int height,
    double scaleFactor,
    const ImageScaleOptions& options = {}) noexcept;

bool CanScaleImage(
    const DecodedImage& source,
    double scaleFactor,
    const ImageScaleOptions& options = {});

bool CanScaleImageToDimensions(
    unsigned int targetWidth,
    unsigned int targetHeight,
    const ImageScaleOptions& options = {}) noexcept;

std::shared_ptr<DecodedImage> ScaleImage(
    const DecodedImage& source,
    double scaleFactor,
    const ImageScaleOptions& options = {},
    std::wstring* errorMessage = nullptr,
    const std::function<bool()>& shouldCancel = {});

std::shared_ptr<DecodedImage> ScaleImageToDimensions(
    const DecodedImage& source,
    unsigned int targetWidth,
    unsigned int targetHeight,
    const ImageScaleOptions& options = {},
    std::wstring* errorMessage = nullptr,
    const std::function<bool()>& shouldCancel = {});

}  // namespace fasticc
