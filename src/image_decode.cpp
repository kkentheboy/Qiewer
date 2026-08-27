#include "image_decode.h"

#include <system_error>

namespace fasticc {

ImageDecodeResult DecodeRasterImage(
    IWICImagingFactory* factory,
    const ImageDecodeRequest& request,
    const RasterDecodeBackend& backend) {
    ImageDecodeResult result;
    if (!factory || request.path.empty() || !backend) {
        result.hr = E_INVALIDARG;
        return result;
    }
    if (request.shouldCancel && request.shouldCancel()) {
        result.status = ImageDecodeStatus::Cancelled;
        result.hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        return result;
    }
    result.hr = backend(factory, request, result.image);
    if (request.shouldCancel && request.shouldCancel()) {
        result.image.reset();
        result.status = ImageDecodeStatus::Cancelled;
        result.hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        return result;
    }
    if (result.hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        result.image.reset();
        result.status = ImageDecodeStatus::Cancelled;
    } else if (SUCCEEDED(result.hr) && result.image) {
        result.status = ImageDecodeStatus::Ok;
    } else if (result.hr == WINCODEC_ERR_COMPONENTNOTFOUND ||
               result.hr == WINCODEC_ERR_UNKNOWNIMAGEFORMAT) {
        result.status = ImageDecodeStatus::Unsupported;
        result.image.reset();
    } else {
        result.status = ImageDecodeStatus::Failed;
        result.image.reset();
        if (SUCCEEDED(result.hr)) result.hr = E_FAIL;
    }
    return result;
}

}  // namespace fasticc
