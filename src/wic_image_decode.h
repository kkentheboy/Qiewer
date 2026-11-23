#pragma once

#include <windows.h>
#include <wincodec.h>

#include <functional>
#include <vector>

namespace fasticc {

UINT ReadExifOrientation(IWICBitmapFrameDecode* frame);
WICBitmapTransformOptions OrientationToTransform(UINT orientation) noexcept;
bool IsWicCmykPixelFormat(const WICPixelFormatGUID& format) noexcept;

HRESULT CreateOrientedSourceFromSource(
    IWICImagingFactory* factory,
    IWICBitmapFrameDecode* metadataFrame,
    IWICBitmapSource* source,
    IWICBitmapSource** output);
HRESULT CreateOrientedSource(
    IWICImagingFactory* factory,
    IWICBitmapFrameDecode* frame,
    IWICBitmapSource** output);
HRESULT CreatePbgraConverter(
    IWICImagingFactory* factory,
    IWICBitmapSource* source,
    IWICBitmapSource** output);
void ComputeScaledDimensions(
    UINT sourceWidth,
    UINT sourceHeight,
    UINT maximumEdge,
    UINT& targetWidth,
    UINT& targetHeight) noexcept;
void ComputeViewportScaledDimensions(
    UINT sourceWidth,
    UINT sourceHeight,
    UINT maximumEdge,
    UINT viewportWidth,
    UINT viewportHeight,
    UINT& targetWidth,
    UINT& targetHeight) noexcept;
HRESULT CreateDecoderNativeScaledSource(
    IWICImagingFactory* factory,
    IWICBitmapFrameDecode* frame,
    UINT targetWidth,
    UINT targetHeight,
    std::vector<BYTE>& backingPixels,
    IWICBitmapSource** output);
HRESULT CreateScaledSource(
    IWICImagingFactory* factory,
    IWICBitmapSource* source,
    UINT targetWidth,
    UINT targetHeight,
    IWICBitmapSource** output);
HRESULT CreateReadOnlyMemoryBitmapSource(
    UINT width,
    UINT height,
    const WICPixelFormatGUID& pixelFormat,
    UINT stride,
    UINT bufferSize,
    const BYTE* pixels,
    IWICBitmapSource** output) noexcept;

HRESULT CopyPixelsToVector(
    IWICBitmapSource* source,
    UINT width,
    UINT height,
    std::vector<BYTE>& output,
    const std::function<bool()>& shouldCancel = {});

}  // namespace fasticc
