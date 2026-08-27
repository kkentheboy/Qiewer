#include "image_decode.h"
#include "wic_image_decode.h"

#include <cstdlib>
#include <iostream>

namespace {

int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "CHECK failed at line " << __LINE__ << ": " #condition "\n"; ++failures; } } while (false)

}  // namespace

int main() {
    using namespace fasticc;
    UINT width = 0u, height = 0u;
    ComputeScaledDimensions(4000u, 3000u, 1000u, width, height);
    CHECK(width == 1000u && height == 750u);
    ComputeScaledDimensions(640u, 480u, 1000u, width, height);
    CHECK(width == 640u && height == 480u);
    CHECK(OrientationToTransform(6u) == WICBitmapTransformRotate90);
    CHECK(OrientationToTransform(99u) == WICBitmapTransformRotate0);

    ImageDecodeRequest request;
    request.path = L"fixture.png";
    auto* fakeFactory = reinterpret_cast<IWICImagingFactory*>(1);
    auto ok = DecodeRasterImage(fakeFactory, request,
        [](IWICImagingFactory*, const ImageDecodeRequest& seen,
           std::shared_ptr<DecodedImage>& output) {
            CHECK(seen.path == L"fixture.png");
            output = std::make_shared<DecodedImage>();
            output->width = 2u;
            output->height = 1u;
            return S_OK;
        });
    CHECK(ok.status == ImageDecodeStatus::Ok);
    CHECK(ok.image && ok.image->width == 2u);

    request.shouldCancel = [] { return true; };
    bool called = false;
    auto cancelled = DecodeRasterImage(fakeFactory, request,
        [&called](IWICImagingFactory*, const ImageDecodeRequest&,
                  std::shared_ptr<DecodedImage>&) {
            called = true;
            return S_OK;
        });
    CHECK(cancelled.status == ImageDecodeStatus::Cancelled);
    CHECK(cancelled.hr == HRESULT_FROM_WIN32(ERROR_CANCELLED));
    CHECK(!called);

    request.shouldCancel = {};
    auto unsupported = DecodeRasterImage(fakeFactory, request,
        [](IWICImagingFactory*, const ImageDecodeRequest&,
           std::shared_ptr<DecodedImage>&) { return WINCODEC_ERR_UNKNOWNIMAGEFORMAT; });
    CHECK(unsupported.status == ImageDecodeStatus::Unsupported);
    CHECK(!unsupported.image);

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
