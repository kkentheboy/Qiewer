#include "wic_image_decode.h"

#include "performance_metrics.h"

#include <propidl.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace fasticc {
namespace {

template <typename T>
void ReleaseCom(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

constexpr UINT FitViewportTargetEdge(
    UINT sourceWidth,
    UINT sourceHeight,
    UINT viewportWidth,
    UINT viewportHeight) noexcept {
    if (sourceWidth == 0u || sourceHeight == 0u ||
        viewportWidth == 0u || viewportHeight == 0u) {
        return 0u;
    }
    const UINT sourceEdge = sourceWidth > sourceHeight ? sourceWidth : sourceHeight;
    if (sourceWidth <= viewportWidth && sourceHeight <= viewportHeight) {
        return sourceEdge;
    }
    const bool widthLimited =
        static_cast<std::uint64_t>(viewportWidth) * sourceHeight <=
        static_cast<std::uint64_t>(viewportHeight) * sourceWidth;
    const std::uint64_t numerator = widthLimited ? viewportWidth : viewportHeight;
    const std::uint64_t denominator = widthLimited ? sourceWidth : sourceHeight;
    const std::uint64_t fitted =
        (static_cast<std::uint64_t>(sourceEdge) * numerator + denominator - 1u) /
        denominator;
    return static_cast<UINT>(fitted > sourceEdge ? sourceEdge : fitted);
}

static_assert(FitViewportTargetEdge(6000u, 4000u, 3800u, 2124u) == 3186u,
    "landscape raster viewport target must be height-limited");
static_assert(FitViewportTargetEdge(4000u, 6000u, 3800u, 2124u) == 2124u,
    "portrait raster viewport target must be height-limited, not use the landscape viewport edge");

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
