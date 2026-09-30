#pragma once

#include "icc_color_core.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace fasticc {
namespace wic_color_detail {

template <typename T>
inline void ReleaseCom(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

inline HRESULT CreatePlainPbgraConverter(
    IWICImagingFactory* factory,
    IWICBitmapSource* source,
    IWICBitmapSource** output) noexcept {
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

inline HRESULT CreateSrgbContext(
    IWICImagingFactory* factory,
    IWICColorContext** output) noexcept {
    if (!factory || !output) return E_INVALIDARG;
    *output = nullptr;
    IWICColorContext* context = nullptr;
    HRESULT hr = factory->CreateColorContext(&context);
    if (SUCCEEDED(hr)) hr = context->InitializeFromExifColorSpace(1u);
    if (SUCCEEDED(hr)) {
        *output = context;
        context = nullptr;
    }
    ReleaseCom(context);
    return hr;
}

}  // namespace wic_color_detail

inline HRESULT CreateFrameColorManagedPbgraSource(
    IWICImagingFactory* factory,
    IWICBitmapFrameDecode* frame,
    IWICBitmapSource* source,
    IWICBitmapSource** output,
    bool* usedColorTransform = nullptr) noexcept {
    if (!factory || !frame || !source || !output) return E_INVALIDARG;
    *output = nullptr;
    if (usedColorTransform) *usedColorTransform = false;

    UINT contextCount = 0u;
    HRESULT contextHr = frame->GetColorContexts(0u, nullptr, &contextCount);
    contextCount = SUCCEEDED(contextHr) ? std::min<UINT>(contextCount, 8u) : 0u;
    if (contextCount == 0u) {
        return wic_color_detail::CreatePlainPbgraConverter(factory, source, output);
    }

    std::vector<IWICColorContext*> contexts(contextCount, nullptr);
    UINT created = 0u;
    for (; created < contextCount; ++created) {
        if (FAILED(factory->CreateColorContext(&contexts[created])) || !contexts[created]) break;
    }

    UINT actualCount = 0u;
    HRESULT hr = created == contextCount
        ? frame->GetColorContexts(contextCount, contexts.data(), &actualCount)
        : E_OUTOFMEMORY;
    if (SUCCEEDED(hr) && actualCount > 0u && contexts[0]) {
        IWICColorContext* srgb = nullptr;
        IWICColorTransform* transform = nullptr;
        hr = wic_color_detail::CreateSrgbContext(factory, &srgb);
        if (SUCCEEDED(hr)) hr = factory->CreateColorTransformer(&transform);
        if (SUCCEEDED(hr)) {
            hr = transform->Initialize(
                source, contexts[0], srgb, GUID_WICPixelFormat32bppPBGRA);
        }
        if (SUCCEEDED(hr)) {
            *output = transform;
            transform = nullptr;
            if (usedColorTransform) *usedColorTransform = true;
        }
        wic_color_detail::ReleaseCom(transform);
        wic_color_detail::ReleaseCom(srgb);
    }

    for (IWICColorContext*& context : contexts) {
        wic_color_detail::ReleaseCom(context);
    }

    if (SUCCEEDED(hr) && *output) return S_OK;
    return wic_color_detail::CreatePlainPbgraConverter(factory, source, output);
}

inline HRESULT CreateIccColorManagedPbgraSource(
    IWICImagingFactory* factory,
    IWICBitmapSource* source,
    const std::vector<std::uint8_t>& iccProfile,
    IWICBitmapSource** output) noexcept {
    if (!factory || !source || !output) return E_INVALIDARG;
    *output = nullptr;
    if (!icc_core::ValidateProfileBytes(iccProfile) || iccProfile.size() > UINT_MAX) {
        return WINCODEC_ERR_BADIMAGE;
    }

    IWICColorContext* sourceContext = nullptr;
    IWICColorContext* srgb = nullptr;
    IWICColorTransform* transform = nullptr;
    HRESULT hr = factory->CreateColorContext(&sourceContext);
    if (SUCCEEDED(hr)) {
        hr = sourceContext->InitializeFromMemory(
            const_cast<BYTE*>(reinterpret_cast<const BYTE*>(iccProfile.data())),
            static_cast<UINT>(iccProfile.size()));
    }
    if (SUCCEEDED(hr)) hr = wic_color_detail::CreateSrgbContext(factory, &srgb);
    if (SUCCEEDED(hr)) hr = factory->CreateColorTransformer(&transform);
    if (SUCCEEDED(hr)) {
        hr = transform->Initialize(
            source, sourceContext, srgb, GUID_WICPixelFormat32bppPBGRA);
    }
    if (SUCCEEDED(hr)) {
        *output = transform;
        transform = nullptr;
    }
    wic_color_detail::ReleaseCom(transform);
    wic_color_detail::ReleaseCom(srgb);
    wic_color_detail::ReleaseCom(sourceContext);
    return hr;
}

}  // namespace fasticc
