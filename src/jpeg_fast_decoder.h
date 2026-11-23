#pragma once

#include "file_identity.h"
#include "image_types.h"

#include <functional>
#include <string>
#include <vector>

namespace fasticc {

struct FastJpegDecodeResult {
    UINT width = 0;
    UINT height = 0;
    UINT sourceWidth = 0;
    UINT sourceHeight = 0;
    UINT orientation = 1;
    // RGB-family JPEGs may carry only DCF/EXIF color-space metadata rather than
    // an ICC APP2 block. 1 = sRGB, 2 = Adobe RGB, 0 = no reliable hint.
    UINT exifRgbColorSpace = 0;
    bool cancelled = false;
    bool usedLibjpeg = false;
    // CMYK/YCCK JPEGs are decoded into conventional CMYK (0 = no ink,
    // 255 = full ink) so the caller can apply the embedded CMYK ICC profile.
    // RGB-family JPEGs continue to use bgraPixels.
    bool cmyk = false;
    // Set only when a caller explicitly asks the file decoder to reject the
    // known non-cancellable ultra-large progressive-CMYK path before start_decompress.
    bool rejectedPathologicalPrefetch = false;
    bool progressiveDraft = false;
    std::vector<BYTE> bgraPixels;
    std::vector<BYTE> cmykPixels;
    std::vector<BYTE> iccProfile;
};

using ProgressivePreviewCallback = std::function<void(FastJpegDecodeResult&& draft)>;

struct JpegDecodeTraits {
    UINT width = 0u;
    UINT height = 0u;
    bool progressive = false;
    bool cmyk = false;
};

bool FastJpegDecoderAvailable() noexcept;
bool ProbeJpegDecodeTraits(const std::wstring& path, JpegDecodeTraits& traits) noexcept;

bool DecodeJpegFast(
    const std::wstring& path,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage = nullptr);

bool DecodeJpegFast(
    const std::wstring& path,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft);

bool DecodeJpegFast(
    const std::wstring& path,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft,
    UINT fitViewportWidth,
    UINT fitViewportHeight,
    bool rejectPathologicalProgressiveCmyk = false,
    const std::function<bool()>& canSkipProgressiveDraft = {});

bool DecodeJpegFastMemory(
    const std::vector<BYTE>& encodedJpeg,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage = nullptr);

bool DecodeJpegFastMemory(
    const std::vector<BYTE>& encodedJpeg,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft);

bool DecodeJpegFastMemory(
    const std::vector<BYTE>& encodedJpeg,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft,
    UINT fitViewportWidth,
    UINT fitViewportHeight);

struct FastJpegEncodeOptions {
    int quality = 92;
    bool progressive = true;
    bool optimizeHuffman = true;
    bool chroma444 = false;
    unsigned int densityDpi = 0u;
    std::wstring metadataSource;
};

bool EncodeJpegFast(
    const std::wstring& path,
    const DecodedImage& image,
    const FastJpegEncodeOptions& options,
    const std::function<bool()>& shouldCancel = {},
    std::wstring* errorMessage = nullptr,
    FileIdentityRecord* outIdentity = nullptr);

bool EncodeJpegFastMemory(
    const DecodedImage& image,
    const FastJpegEncodeOptions& options,
    std::vector<BYTE>& encodedOut,
    const std::function<bool()>& shouldCancel = {},
    std::wstring* errorMessage = nullptr);

bool WriteJpegBytesToCreatedFile(
    const std::wstring& path,
    const std::vector<BYTE>& encodedBytes,
    FileIdentityRecord* outIdentity = nullptr,
    std::wstring* errorMessage = nullptr);

}  // namespace fasticc
