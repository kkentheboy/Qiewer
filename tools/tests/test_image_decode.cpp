#include "decoded_image_surface_adapter.h"
#include "image_decode.h"
#include "image_surface.h"
#include "wic_image_decode.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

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

    // PR03: base pixel formats must describe legacy 8-bit layouts without
    // changing the production decoder path, while leaving room for 16/float.
    std::size_t bytesPerPixel = 0u;
    const PixelFormat rgb8{SampleType::UNorm8, ChannelLayout::RGB, AlphaMode::None};
    const PixelFormat bgr8{SampleType::UNorm8, ChannelLayout::BGR, AlphaMode::None};
    const PixelFormat bgra8{
        SampleType::UNorm8, ChannelLayout::BGRA, AlphaMode::Premultiplied};
    const PixelFormat bgra16{
        SampleType::UNorm16, ChannelLayout::BGRA, AlphaMode::Premultiplied};
    const PixelFormat rgbFloat{
        SampleType::Float32, ChannelLayout::RGB, AlphaMode::None};
    CHECK(rgb8.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 3u);
    CHECK(bgr8.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 3u);
    CHECK(bgra8.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 4u);
    CHECK(bgra16.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 8u);
    CHECK(rgbFloat.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 12u);

    ColorDescriptor workingColor{};
    workingColor.state = ColorState::Working;
    workingColor.encoding = ColorEncoding::SRGB;
    workingColor.profile = {ColorProfileKind::StandardSRGB, "sRGB"};

    auto owned = ImageSurface::CreateOwned(
        {2u, 1u, 8u}, bgra8, workingColor,
        std::vector<std::uint8_t>{1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u});
    CHECK(owned && owned->BackingKind() == SurfaceBackingKind::CpuOwned);
    CHECK(owned && owned->ByteSize() == 8u && owned->Data()[4] == 5u);
    CHECK(!ImageSurface::CreateOwned({2u, 1u, 8u}, bgra8, workingColor, {}));
    CHECK(ImageSurface::CreateOwned({0u, 0u, 0u}, bgra8, workingColor, {}));

    std::size_t requiredBytes = 0u;
    CHECK(!TryComputeRequiredBytes(
        (std::numeric_limits<std::size_t>::max)() / 2u + 1u, 3u, requiredBytes));

    auto externalBytes = std::make_shared<std::vector<std::uint8_t>>(
        std::initializer_list<std::uint8_t>{9u, 10u, 11u, 12u});
    std::shared_ptr<const void> externalLifetime = externalBytes;
    auto external = ImageSurface::CreateExternalReadOnly(
        {1u, 1u, 4u}, bgra8, workingColor,
        externalBytes->data(), externalBytes->size(), externalLifetime);
    externalBytes.reset();
    externalLifetime.reset();
    CHECK(external && external->BackingKind() == SurfaceBackingKind::ExternalReadOnly);
    CHECK(external && external->Data()[2] == 11u);

    auto gpuDescriptor = ImageSurface::CreateResourceDescriptor(
        {64u, 64u, 0u}, bgra16, workingColor,
        {SurfaceBackingKind::GpuDescriptor, 42u});
    auto sharedDescriptor = ImageSurface::CreateResourceDescriptor(
        {64u, 64u, 0u}, rgbFloat, workingColor,
        {SurfaceBackingKind::SharedDescriptor, 84u});
    CHECK(gpuDescriptor && gpuDescriptor->Data() == nullptr &&
        gpuDescriptor->ResourceDescriptor().resourceToken == 42u);
    CHECK(sharedDescriptor && sharedDescriptor->BackingKind() == SurfaceBackingKind::SharedDescriptor);

    auto view = SurfaceView::Create(owned, {1u, 0u, 1u, 1u}, 2u);
    CHECK(view && view->Surface().get() == owned.get());
    CHECK(view && view->Rect().x == 1u && view->ResolutionLevel() == 2u);
    CHECK(!SurfaceView::Create(owned, {2u, 0u, 1u, 1u}, 0u));

    // Legacy adapter is intentionally off the production fast path. It copies
    // bytes into the new contract and the test verifies byte-for-byte parity.
    DecodedImage legacy;
    legacy.width = 2u;
    legacy.height = 1u;
    legacy.sourceWidth = 4000u;
    legacy.sourceHeight = 3000u;
    legacy.maximumDecodedEdge = 1000u;
    legacy.srgbPixels = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    legacy.displayPixels = {8u, 7u, 6u, 5u, 4u, 3u, 2u, 1u};
    legacy.usedEmbeddedIcc = true;
    legacy.fromRawPreview = true;

    DecodedImageAdapterContext adapterContext;
    adapterContext.embeddedSourceProfile = {
        ColorProfileKind::Embedded, "sha256:fixture-profile"};
    adapterContext.displayProfile = {ColorProfileKind::Monitor, "monitor:fixture"};
    adapterContext.generation = GenerationTag(17u);
    const auto adapted = AdaptDecodedImageToRendition(legacy, adapterContext);
    CHECK(adapted.ok);
    CHECK(adapted.rendition.quality == ImageRenditionQuality::Preview);
    CHECK(adapted.rendition.generation.Value() == 17u);
    CHECK(adapted.rendition.sourceDimensions.width == 4000u &&
        adapted.rendition.decodedDimensions.width == 2u);
    CHECK(adapted.rendition.sourceProfile.identity == "sha256:fixture-profile");
    CHECK(adapted.rendition.workingSurface &&
        adapted.rendition.workingSurface->Color().state == ColorState::Working);
    CHECK(adapted.rendition.displayPreparedSurface &&
        adapted.rendition.displayPreparedSurface->Color().state == ColorState::DisplayPrepared);
    CHECK(adapted.rendition.workingSurface &&
        std::memcmp(adapted.rendition.workingSurface->Data(), legacy.srgbPixels.data(),
            legacy.srgbPixels.size()) == 0);
    CHECK(adapted.rendition.displayPreparedSurface &&
        std::memcmp(adapted.rendition.displayPreparedSurface->Data(), legacy.displayPixels.data(),
            legacy.displayPixels.size()) == 0);

    DecodedImage unknownEmbedded = legacy;
    unknownEmbedded.displayPixels.clear();
    DecodedImageAdapterContext legacyOnlyContext;
    const auto legacyOnly = AdaptDecodedImageToRendition(unknownEmbedded, legacyOnlyContext);
    CHECK(legacyOnly.ok);
    CHECK(legacyOnly.rendition.sourceProfile.kind == ColorProfileKind::Embedded);
    CHECK(!legacyOnly.rendition.sourceProfile.HasIdentity());

    DecodedImage brokenIcc = legacy;
    brokenIcc.usedEmbeddedIcc = false;
    brokenIcc.ignoredBrokenIcc = true;
    const auto brokenAdapted = AdaptDecodedImageToRendition(brokenIcc);
    CHECK(brokenAdapted.ok);
    CHECK(brokenAdapted.rendition.ignoredBrokenIcc);
    CHECK(brokenAdapted.rendition.sourceProfile.kind == ColorProfileKind::StandardSRGB);

    DecodedImage malformed = legacy;
    malformed.srgbPixels.resize(3u);
    CHECK(!AdaptDecodedImageToRendition(malformed, adapterContext).ok);

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
