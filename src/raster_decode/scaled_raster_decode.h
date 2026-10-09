#pragma once

#include <windows.h>
#include <wincodec.h>

#include <functional>
#include <string>
#include <vector>

namespace fasticc {

// Execution-only codec adapter. ImageLoadRuntime/DecodePath owns request
// identity, cancellation, quality policy, cache admission and commit checks;
// this helper only attempts to produce a bounded decoder source.
//
// expectedWidth/expectedHeight are the raw WebP frame dimensions reported by
// the caller's WIC metadata frame, before orientation. The returned source is
// also raw/orientation-neutral 32bpp PBGRA. The caller keeps backingPixels alive
// for the lifetime of output because the WIC bitmap is backed by that memory.
//
// S_FALSE means that this optional path declines the request and the caller
// should use its existing decoder path. In particular, animated WebP, metadata
// size mismatch, non-shrinking requests, oversized input and decode errors all
// return S_FALSE. Only cooperative cancellation returns ERROR_CANCELLED.
HRESULT CreateWebpScaledSource(
    IWICImagingFactory* factory,
    const std::wstring& path,
    UINT expectedWidth,
    UINT expectedHeight,
    UINT targetWidth,
    UINT targetHeight,
    std::vector<BYTE>& backingPixels,
    IWICBitmapSource** output,
    const std::function<bool()>& shouldCancel = {},
    bool metadataExposesColorContext = false);

// Whole-image browse sampling. RGB/CMYK remain source samples for the caller's
// existing orientation/ICC pipeline. A single strip still decodes that full strip.
HRESULT CreateTiffSampledSource(
    IWICImagingFactory* factory, const std::wstring& path,
    UINT expectedWidth, UINT expectedHeight, UINT targetWidth, UINT targetHeight,
    std::vector<BYTE>& backingPixels, IWICBitmapSource** output,
    const std::function<bool()>& shouldCancel = {});

}  // namespace fasticc
