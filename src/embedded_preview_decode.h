#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "image_types.h"

#include <cstddef>
#include <vector>

namespace fasticc {

bool ReadPsdDimensionsFromBytes(const std::vector<BYTE>& bytes, UINT& width, UINT& height) noexcept;
bool DecodePackBitsRow(
    const std::vector<BYTE>& compressed,
    std::size_t expectedBytes,
    std::vector<BYTE>& row);
bool ExtractPsdThumbnailJpeg(const std::vector<BYTE>& psdBytes, std::vector<BYTE>& output);
bool ExtractAiXmpThumbnail(const std::vector<BYTE>& bytes, std::vector<BYTE>& output);
bool ExtractLargestEmbeddedJpeg(const std::vector<BYTE>& bytes, std::vector<BYTE>& output);
bool StripAllJpegIccBlocks(const std::vector<BYTE>& bytes, std::vector<BYTE>& sanitized);

// A crop rectangle uses half-open pixel coordinates. The detector only reports
// a crop when an oriented PBGRA preview contains symmetric, opaque, near-black
// edge bars whose resulting aspect ratio agrees with the real oriented source
// dimensions. sourceGeometryVerified is also true when the uncropped preview's
// aspect ratio already agrees within thumbnail rounding tolerance.
struct EmbeddedPreviewCropRect final {
    UINT left = 0u;
    UINT top = 0u;
    UINT right = 0u;
    UINT bottom = 0u;
    bool cropped = false;
    bool sourceGeometryVerified = false;
};

EmbeddedPreviewCropRect DetectEmbeddedPreviewCrop(
    const std::vector<BYTE>& pbgra,
    UINT thumbnailWidth,
    UINT thumbnailHeight,
    UINT sourceWidth,
    UINT sourceHeight) noexcept;

// Materialize a tightly-packed 32bpp PBGRA crop.  The input is not mutated;
// true means the dimensions and output buffer are valid, including when the
// rectangle is the full image.  False means the input or rectangle is invalid
// or the output allocation failed.
bool CropEmbeddedPreviewPbgra(
    const std::vector<BYTE>& pbgra,
    UINT thumbnailWidth,
    UINT thumbnailHeight,
    const EmbeddedPreviewCropRect& crop,
    std::vector<BYTE>& output,
    UINT& outputWidth,
    UINT& outputHeight) noexcept;

}  // namespace fasticc
