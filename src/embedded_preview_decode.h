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

}  // namespace fasticc
