#include "wic_image_decode.h"

#include "performance_metrics.h"
#include "raster_viewport_geometry.h"

#include <propidl.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>

namespace fasticc {
namespace {

template <typename T>
void ReleaseCom(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}


}  // namespace

UINT ReadExifOrientation(IWICBitmapFrameDecode* frame) {
    if (!frame) return 1u;
    IWICMetadataQueryReader* reader = nullptr;
    if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader) return 1u;
    static const wchar_t* kQueries[] = {
        L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}", L"/xmp/tiff:Orientation"};
    UINT orientation = 1u;
    for (const wchar_t* query : kQueries) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(reader->GetMetadataByName(query, &value))) {
            switch (value.vt) {
                case VT_UI1: orientation = value.bVal; break;
                case VT_UI2: orientation = value.uiVal; break;
                case VT_UI4: orientation = value.ulVal; break;
                case VT_I1: orientation = static_cast<UINT>(value.cVal); break;
                case VT_I2: orientation = static_cast<UINT>(value.iVal); break;
                case VT_I4: orientation = static_cast<UINT>(value.lVal); break;
                default: break;
            }
            PropVariantClear(&value);
            if (orientation >= 1u && orientation <= 8u) break;
            orientation = 1u;
        } else {
            PropVariantClear(&value);
        }
    }
    reader->Release();
    return orientation;
}

WICBitmapTransformOptions OrientationToTransform(UINT orientation) noexcept {
    switch (orientation) {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return static_cast<WICBitmapTransformOptions>(
            WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return static_cast<WICBitmapTransformOptions>(
            WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 8: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
    }
}

bool IsWicCmykPixelFormat(const WICPixelFormatGUID& format) noexcept {
    return IsEqualGUID(format, GUID_WICPixelFormat32bppCMYK) ||
        IsEqualGUID(format, GUID_WICPixelFormat64bppCMYK) ||
        IsEqualGUID(format, GUID_WICPixelFormat40bppCMYKAlpha) ||
        IsEqualGUID(format, GUID_WICPixelFormat80bppCMYKAlpha);
}

HRESULT CreateOrientedSourceFromSource(
    IWICImagingFactory* factory,
    IWICBitmapFrameDecode* metadataFrame,
    IWICBitmapSource* source,
    IWICBitmapSource** output) {
    if (!factory || !metadataFrame || !source || !output) return E_INVALIDARG;
    *output = nullptr;
    const auto transform = OrientationToTransform(ReadExifOrientation(metadataFrame));
    if (transform == WICBitmapTransformRotate0) {
        source->AddRef();
        *output = source;
        return S_OK;
    }
    IWICBitmapFlipRotator* rotator = nullptr;
    HRESULT hr = factory->CreateBitmapFlipRotator(&rotator);
    if (SUCCEEDED(hr)) hr = rotator->Initialize(source, transform);
    if (SUCCEEDED(hr)) {
        *output = rotator;
        rotator = nullptr;
    }
    ReleaseCom(rotator);
    return hr;
}

HRESULT CreateOrientedSource(
    IWICImagingFactory* factory,
    IWICBitmapFrameDecode* frame,
    IWICBitmapSource** output) {
    return CreateOrientedSourceFromSource(factory, frame, frame, output);
}

HRESULT CreatePbgraConverter(
    IWICImagingFactory* factory,
    IWICBitmapSource* source,
    IWICBitmapSource** output) {
    if (!factory || !source || !output) return E_INVALIDARG;
    *output = nullptr;
    IWICFormatConverter* converter = nullptr;
    HRESULT hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr)) {
        hr = converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr)) {
        *output = converter;
        converter = nullptr;
    }
    ReleaseCom(converter);
    return hr;
}

void ComputeScaledDimensions(
    UINT sourceWidth,
    UINT sourceHeight,
    UINT maximumEdge,
    UINT& targetWidth,
    UINT& targetHeight) noexcept {
    targetWidth = sourceWidth;
    targetHeight = sourceHeight;
    if (maximumEdge == 0u || sourceWidth == 0u || sourceHeight == 0u ||
        std::max(sourceWidth, sourceHeight) <= maximumEdge) return;
    const double scale = static_cast<double>(maximumEdge) /
        static_cast<double>(std::max(sourceWidth, sourceHeight));
    targetWidth = std::max<UINT>(1u, static_cast<UINT>(std::llround(sourceWidth * scale)));
    targetHeight = std::max<UINT>(1u, static_cast<UINT>(std::llround(sourceHeight * scale)));
}

void ComputeViewportScaledDimensions(
    UINT sourceWidth,
    UINT sourceHeight,
    UINT maximumEdge,
    UINT viewportWidth,
    UINT viewportHeight,
    UINT& targetWidth,
    UINT& targetHeight) noexcept {
    UINT effectiveEdge = maximumEdge;
    // maximumEdge == 0 is the Native/Full contract. Exact Fit dimensions are
    // advisory only for bounded ViewportReady requests and must never shrink
    // an explicit full-resolution decode.
    if (effectiveEdge != 0u) {
        const UINT fitEdge = FitViewportTargetEdge(
            sourceWidth, sourceHeight, viewportWidth, viewportHeight);
        if (fitEdge != 0u && fitEdge < effectiveEdge) {
            effectiveEdge = fitEdge;
        }
    }
    ComputeScaledDimensions(
        sourceWidth, sourceHeight, effectiveEdge, targetWidth, targetHeight);
}

HRESULT CreateDecoderNativeScaledSource(
    IWICImagingFactory* factory,
    IWICBitmapFrameDecode* frame,
    UINT targetWidth,
    UINT targetHeight,
    std::vector<BYTE>& backingPixels,
    IWICBitmapSource** output) {
    if (!factory || !frame || !output || targetWidth == 0u || targetHeight == 0u) return E_INVALIDARG;
    *output = nullptr;
    backingPixels.clear();
    UINT sourceWidth = 0u, sourceHeight = 0u;
    HRESULT hr = frame->GetSize(&sourceWidth, &sourceHeight);
    if (FAILED(hr) || sourceWidth == 0u || sourceHeight == 0u ||
        (sourceWidth == targetWidth && sourceHeight == targetHeight)) {
        return FAILED(hr) ? hr : S_FALSE;
    }
    IWICBitmapSourceTransform* transform = nullptr;
    hr = frame->QueryInterface(IID_PPV_ARGS(&transform));
    if (FAILED(hr) || !transform) {
        ReleaseCom(transform);
        return S_FALSE;
    }
    UINT nativeWidth = targetWidth, nativeHeight = targetHeight;
    hr = transform->GetClosestSize(&nativeWidth, &nativeHeight);
    if (FAILED(hr) || nativeWidth == 0u || nativeHeight == 0u ||
        nativeWidth >= sourceWidth && nativeHeight >= sourceHeight) {
        ReleaseCom(transform);
        return S_FALSE;
    }
    WICPixelFormatGUID frameFormat{};
    if (FAILED(frame->GetPixelFormat(&frameFormat))) {
        ReleaseCom(transform);
        return S_FALSE;
    }
    const bool preserveCmyk = IsEqualGUID(frameFormat, GUID_WICPixelFormat32bppCMYK);
    WICPixelFormatGUID pixelFormat = preserveCmyk
        ? GUID_WICPixelFormat32bppCMYK : GUID_WICPixelFormat32bppBGRA;
    if (FAILED(transform->GetClosestPixelFormat(&pixelFormat)) ||
        (preserveCmyk && !IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppCMYK))) {
        ReleaseCom(transform);
        return S_FALSE;
    }
    UINT bytesPerPixel = 0u;
    if (IsEqualGUID(pixelFormat, GUID_WICPixelFormat24bppBGR)) bytesPerPixel = 3u;
    else if (IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA) ||
             IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGR) ||
             IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppPBGRA) ||
             IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppCMYK)) bytesPerPixel = 4u;
    else {
        if (preserveCmyk) {
            ReleaseCom(transform);
            return S_FALSE;
        }
        WICPixelFormatGUID preferred = GUID_WICPixelFormat24bppBGR;
        if (FAILED(transform->GetClosestPixelFormat(&preferred)) ||
            !IsEqualGUID(preferred, GUID_WICPixelFormat24bppBGR)) {
            ReleaseCom(transform);
            return S_FALSE;
        }
        pixelFormat = preferred;
        bytesPerPixel = 3u;
    }
    BOOL supported = FALSE;
    if (FAILED(transform->DoesSupportTransform(WICBitmapTransformRotate0, &supported)) || !supported) {
        ReleaseCom(transform);
        return S_FALSE;
    }
    const std::uint64_t stride64 = static_cast<std::uint64_t>(nativeWidth) * bytesPerPixel;
    const std::uint64_t bytes64 = stride64 * nativeHeight;
    if (stride64 > UINT_MAX || bytes64 > UINT_MAX || bytes64 > SIZE_MAX) {
        ReleaseCom(transform);
        return E_OUTOFMEMORY;
    }
    try {
        backingPixels.resize(static_cast<std::size_t>(bytes64));
    } catch (...) {
        ReleaseCom(transform);
        return E_OUTOFMEMORY;
    }
    hr = transform->CopyPixels(nullptr, nativeWidth, nativeHeight, &pixelFormat,
        WICBitmapTransformRotate0, static_cast<UINT>(stride64),
        static_cast<UINT>(bytes64), backingPixels.data());
    ReleaseCom(transform);
    if (FAILED(hr)) {
        backingPixels.clear();
        return hr;
    }
    IWICBitmap* bitmap = nullptr;
    hr = factory->CreateBitmapFromMemory(nativeWidth, nativeHeight, pixelFormat,
        static_cast<UINT>(stride64), static_cast<UINT>(bytes64), backingPixels.data(), &bitmap);
    if (SUCCEEDED(hr)) {
        *output = bitmap;
        bitmap = nullptr;
    }
    ReleaseCom(bitmap);
    if (FAILED(hr)) backingPixels.clear();
    return hr;
}

HRESULT CreateScaledSource(
    IWICImagingFactory* factory,
    IWICBitmapSource* source,
    UINT targetWidth,
    UINT targetHeight,
    IWICBitmapSource** output) {
    ScopedPerformanceStage timing(PerformanceStage::Resize);
    if (!factory || !source || !output || targetWidth == 0u || targetHeight == 0u) return E_INVALIDARG;
    *output = nullptr;
    UINT sourceWidth = 0u, sourceHeight = 0u;
    HRESULT hr = source->GetSize(&sourceWidth, &sourceHeight);
    if (FAILED(hr)) return hr;
    if (sourceWidth == targetWidth && sourceHeight == targetHeight) {
        source->AddRef();
        *output = source;
        return S_OK;
    }
    IWICBitmapScaler* scaler = nullptr;
    hr = factory->CreateBitmapScaler(&scaler);
    if (SUCCEEDED(hr)) {
        hr = scaler->Initialize(source, targetWidth, targetHeight, WICBitmapInterpolationModeFant);
    }
    if (SUCCEEDED(hr)) {
        *output = scaler;
        scaler = nullptr;
    }
    ReleaseCom(scaler);
    return hr;
}

namespace {

UINT BytesPerPixelForWicFormat(const WICPixelFormatGUID& format) noexcept {
    if (IsEqualGUID(format, GUID_WICPixelFormat32bppPBGRA) ||
        IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA) ||
        IsEqualGUID(format, GUID_WICPixelFormat32bppBGR) ||
        IsEqualGUID(format, GUID_WICPixelFormat32bppRGBA) ||
        IsEqualGUID(format, GUID_WICPixelFormat32bppPRGBA) ||
        IsEqualGUID(format, GUID_WICPixelFormat32bppRGB) ||
        IsEqualGUID(format, GUID_WICPixelFormat32bppCMYK)) {
        return 4u;
    }
    if (IsEqualGUID(format, GUID_WICPixelFormat24bppBGR) ||
        IsEqualGUID(format, GUID_WICPixelFormat24bppRGB)) {
        return 3u;
    }
    if (IsEqualGUID(format, GUID_WICPixelFormat8bppGray)) {
        return 1u;
    }
    if (IsEqualGUID(format, GUID_WICPixelFormat16bppGray)) {
        return 2u;
    }
    if (IsEqualGUID(format, GUID_WICPixelFormat48bppRGB) ||
        IsEqualGUID(format, GUID_WICPixelFormat48bppBGR)) {
        return 6u;
    }
    if (IsEqualGUID(format, GUID_WICPixelFormat64bppBGRA) ||
        IsEqualGUID(format, GUID_WICPixelFormat64bppPBGRA) ||
        IsEqualGUID(format, GUID_WICPixelFormat64bppRGBA) ||
        IsEqualGUID(format, GUID_WICPixelFormat64bppPRGBA) ||
        IsEqualGUID(format, GUID_WICPixelFormat64bppCMYK)) {
        return 8u;
    }
    return 0u;
}

// Execution-only zero-copy read-only IWICBitmapSource adapter over caller-owned
// memory. Thread-safe for concurrent CopyPixels reads across disjoint rows.
class ReadOnlyMemoryBitmapSource final : public IWICBitmapSource {
public:
    ReadOnlyMemoryBitmapSource(
        UINT width,
        UINT height,
        const WICPixelFormatGUID& pixelFormat,
        UINT stride,
        UINT bytesPerPixel,
        const BYTE* pixels) noexcept
        : width_(width),
          height_(height),
          pixelFormat_(pixelFormat),
          stride_(stride),
          bytesPerPixel_(bytesPerPixel),
          pixels_(pixels) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IWICBitmapSource)) {
            *object = static_cast<IWICBitmapSource*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&refs_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = static_cast<ULONG>(InterlockedDecrement(&refs_));
        if (remaining == 0u) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE GetSize(UINT* puiWidth, UINT* puiHeight) override {
        if (!puiWidth || !puiHeight) return E_POINTER;
        *puiWidth = width_;
        *puiHeight = height_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPixelFormat(WICPixelFormatGUID* pPixelFormat) override {
        if (!pPixelFormat) return E_POINTER;
        *pPixelFormat = pixelFormat_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetResolution(double* pDpiX, double* pDpiY) override {
        if (!pDpiX || !pDpiY) return E_POINTER;
        *pDpiX = 96.0;
        *pDpiY = 96.0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CopyPalette(IWICPalette*) override {
        return WINCODEC_ERR_PALETTEUNAVAILABLE;
    }

    HRESULT STDMETHODCALLTYPE CopyPixels(
        const WICRect* prc,
        UINT cbStride,
        UINT cbBufferSize,
        BYTE* pbBuffer) override {
        if (!pbBuffer) return E_INVALIDARG;
        WICRect rect{0, 0, static_cast<INT>(width_), static_cast<INT>(height_)};
        if (prc) rect = *prc;
        if (rect.X < 0 || rect.Y < 0 || rect.Width < 0 || rect.Height < 0) return E_INVALIDARG;
        if (rect.Width == 0 || rect.Height == 0) return S_OK;
        const std::uint64_t xEnd = static_cast<std::uint64_t>(rect.X) + static_cast<std::uint64_t>(rect.Width);
        const std::uint64_t yEnd = static_cast<std::uint64_t>(rect.Y) + static_cast<std::uint64_t>(rect.Height);
        if (xEnd > width_ || yEnd > height_) return E_INVALIDARG;
        const std::uint64_t rowCopyBytes64 =
            static_cast<std::uint64_t>(rect.Width) * static_cast<std::uint64_t>(bytesPerPixel_);
        if (rowCopyBytes64 > cbStride) return E_INVALIDARG;
        const std::uint64_t requiredBytes64 =
            static_cast<std::uint64_t>(rect.Height - 1) * static_cast<std::uint64_t>(cbStride) +
            rowCopyBytes64;
        if (requiredBytes64 > cbBufferSize) return WINCODEC_ERR_INSUFFICIENTBUFFER;

        const std::size_t rowCopyBytes = static_cast<std::size_t>(rowCopyBytes64);
        const std::size_t xOffset = static_cast<std::size_t>(rect.X) * static_cast<std::size_t>(bytesPerPixel_);
        if (rect.X == 0 && static_cast<UINT>(rect.Width) == width_ && cbStride == stride_) {
            const BYTE* src = pixels_ + static_cast<std::size_t>(rect.Y) * static_cast<std::size_t>(stride_);
            std::memcpy(pbBuffer, src, static_cast<std::size_t>(rect.Height) * static_cast<std::size_t>(stride_));
            return S_OK;
        }
        for (INT y = 0; y < rect.Height; ++y) {
            const BYTE* src = pixels_ +
                static_cast<std::size_t>(rect.Y + y) * static_cast<std::size_t>(stride_) + xOffset;
            BYTE* dst = pbBuffer + static_cast<std::size_t>(y) * static_cast<std::size_t>(cbStride);
            std::memcpy(dst, src, rowCopyBytes);
        }
        return S_OK;
    }

private:
    ~ReadOnlyMemoryBitmapSource() = default;

    volatile LONG refs_ = 1;
    UINT width_ = 0u;
    UINT height_ = 0u;
    WICPixelFormatGUID pixelFormat_{};
    UINT stride_ = 0u;
    UINT bytesPerPixel_ = 0u;
    const BYTE* pixels_ = nullptr;
};

}  // namespace

HRESULT CreateReadOnlyMemoryBitmapSource(
    UINT width,
    UINT height,
    const WICPixelFormatGUID& pixelFormat,
    UINT stride,
    UINT bufferSize,
    const BYTE* pixels,
    IWICBitmapSource** output) noexcept {
    if (!output) return E_POINTER;
    *output = nullptr;
    if (width == 0u || height == 0u || !pixels) return E_INVALIDARG;
    const UINT bpp = BytesPerPixelForWicFormat(pixelFormat);
    if (bpp == 0u) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    const std::uint64_t minStride = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(bpp);
    if (stride < minStride) return E_INVALIDARG;
    const std::uint64_t requiredBytes =
        static_cast<std::uint64_t>(height - 1u) * static_cast<std::uint64_t>(stride) + minStride;
    if (requiredBytes > bufferSize) return E_INVALIDARG;
    auto* source = new (std::nothrow) ReadOnlyMemoryBitmapSource(
        width, height, pixelFormat, stride, bpp, pixels);
    if (!source) return E_OUTOFMEMORY;
    *output = source;
    return S_OK;
}

HRESULT CopyPixelsToVector(
    IWICBitmapSource* source,
    UINT width,
    UINT height,
    std::vector<BYTE>& output,
    const std::function<bool()>& shouldCancel) {
    if (!source || width == 0u || height == 0u) return E_INVALIDARG;
    const std::uint64_t stride64 = static_cast<std::uint64_t>(width) * 4ull;
    const std::uint64_t size64 = stride64 * height;
    if (stride64 > UINT_MAX || size64 > UINT_MAX || size64 > SIZE_MAX) return E_OUTOFMEMORY;
    if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    try {
        output.resize(static_cast<std::size_t>(size64));
    } catch (...) {
        output.clear();
        return E_OUTOFMEMORY;
    }
    HRESULT hr = S_OK;
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(width) * height;
    if (!shouldCancel || pixelCount <= 1'000'000ull) {
        hr = source->CopyPixels(nullptr, static_cast<UINT>(stride64),
            static_cast<UINT>(size64), output.data());
    } else {
        constexpr UINT kRowsPerChunk = 128u;
        for (UINT y = 0u; y < height; y += kRowsPerChunk) {
            if (shouldCancel()) {
                hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                break;
            }
            const UINT rows = std::min<UINT>(kRowsPerChunk, height - y);
            WICRect rect{0, static_cast<INT>(y), static_cast<INT>(width), static_cast<INT>(rows)};
            const std::uint64_t chunkBytes64 = stride64 * rows;
            hr = source->CopyPixels(&rect, static_cast<UINT>(stride64),
                static_cast<UINT>(chunkBytes64),
                output.data() + static_cast<std::size_t>(stride64) * y);
            if (FAILED(hr)) break;
        }
    }
    if (FAILED(hr)) output.clear();
    return hr;
}

}  // namespace fasticc
