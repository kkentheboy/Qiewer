#pragma once

#include <windows.h>
#include <wincodec.h>

#include "image_types.h"
#include "region_request.h"

#include <functional>
#include <memory>
#include <string>

namespace fasticc {

enum class ImageDecodeStatus { Ok, Cancelled, Unsupported, Failed };

struct ImageDecodeRequest {
    std::wstring path;
    std::wstring monitorProfilePath;
    UINT maximumEdge = 0u;
    bool sequenceProxy = false;
    bool backgroundPrefetch = false;
    bool preferEmbeddedPsdPreview = false;
    std::function<bool()> shouldCancel;
    std::function<void(std::shared_ptr<DecodedImage>)> onProgressiveDraft;
    UINT fitViewportWidth = 0u;
    UINT fitViewportHeight = 0u;
    bool boundedFirstFrame = false;
    std::function<bool()> canSkipProgressiveDraft;
};

struct ImageDecodeResult {
    ImageDecodeStatus status = ImageDecodeStatus::Failed;
    HRESULT hr = E_FAIL;
    std::shared_ptr<DecodedImage> image;
    bool usedWic = false;
    bool usedFastJpeg = false;
    bool usedEmbeddedPreview = false;
};

// Current raster backends can produce bounded preview/full outputs but do not
// provide true source-region decode. Keep Region=false so LargeRaster never
// mistakes output scaling for partial source I/O.
inline constexpr ImageSourceCapabilities RasterDecodeCapabilities() noexcept {
    return LegacyFullFrameCapabilities(true);
}

using RasterDecodeBackend = std::function<HRESULT(
    IWICImagingFactory*, const ImageDecodeRequest&, std::shared_ptr<DecodedImage>&)>;

ImageDecodeResult DecodeRasterImage(
    IWICImagingFactory* factory,
    const ImageDecodeRequest& request,
    const RasterDecodeBackend& backend);

}  // namespace fasticc
