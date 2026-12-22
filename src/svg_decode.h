#pragma once

#include "image_types.h"

#include <d2d1_3.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace fasticc {

constexpr UINT kSvgHighResMaximumEdge = 4096u;
constexpr UINT kSvgDefaultInitialMinimumEdge = 1024u;
constexpr std::uint64_t kMaxSvgFileBytes = 64ull * 1024ull * 1024ull;

namespace svg_decode {

template <typename T>
inline void ReleaseCom(T*& ptr) noexcept {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

inline bool LooksLikeSvg(const std::vector<BYTE>& encoded) noexcept {
    if (encoded.size() < 5u) return false;
    std::size_t offset = 0u;
    if (encoded.size() >= 3u && encoded[0] == 0xefu && encoded[1] == 0xbbu && encoded[2] == 0xbfu) {
        offset = 3u;
    }
    const std::size_t limit = std::min<std::size_t>(encoded.size(), offset + 16384u);
    while (offset < limit && (encoded[offset] == ' ' || encoded[offset] == '\t' ||
           encoded[offset] == '\r' || encoded[offset] == '\n')) {
        ++offset;
    }
    if (offset >= limit || encoded[offset] != '<') return false;
    std::string head;
    try {
        head.assign(reinterpret_cast<const char*>(encoded.data() + offset), limit - offset);
    } catch (...) {
        return false;
    }
    const std::size_t svg = head.find("<svg");
    if (svg == std::string::npos || svg > 8192u) return false;
    const std::size_t end = svg + 4u;
    return end >= head.size() || head[end] == ' ' || head[end] == '\t' ||
        head[end] == '\r' || head[end] == '\n' || head[end] == '>';
}

inline bool ParseSvgNumber(std::string_view text, double& value) noexcept {
    value = 0.0;
    if (text.empty()) return false;
    std::string temp;
    try {
        temp.assign(text.data(), text.size());
    } catch (...) {
        return false;
    }
    char* end = nullptr;
    const double number = std::strtod(temp.c_str(), &end);
    if (!end || end == temp.c_str() || !std::isfinite(number) || number <= 0.0) return false;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    std::string unit(end);
    while (!unit.empty() && (unit.back() == ' ' || unit.back() == '\t' ||
           unit.back() == '\r' || unit.back() == '\n')) {
        unit.pop_back();
    }
    double factor = 1.0;
    if (unit.empty() || unit == "px") factor = 1.0;
    else if (unit == "pt") factor = 96.0 / 72.0;
    else if (unit == "pc") factor = 16.0;
    else if (unit == "in") factor = 96.0;
    else if (unit == "cm") factor = 96.0 / 2.54;
    else if (unit == "mm") factor = 96.0 / 25.4;
    else if (unit == "q") factor = 96.0 / 101.6;
    else return false;
    value = number * factor;
    return std::isfinite(value) && value > 0.0;
}

inline bool ReadSvgAttribute(std::string_view tag, std::string_view name, std::string_view& value) noexcept {
    value = {};
    std::size_t pos = 0u;
    while ((pos = tag.find(name, pos)) != std::string_view::npos) {
        const bool leftOk = pos == 0u || tag[pos - 1u] == ' ' || tag[pos - 1u] == '\t' ||
            tag[pos - 1u] == '\r' || tag[pos - 1u] == '\n';
        std::size_t p = pos + name.size();
        while (p < tag.size() && (tag[p] == ' ' || tag[p] == '\t' || tag[p] == '\r' || tag[p] == '\n')) {
            ++p;
        }
        if (!leftOk || p >= tag.size() || tag[p] != '=') {
            pos += name.size();
            continue;
        }
        ++p;
        while (p < tag.size() && (tag[p] == ' ' || tag[p] == '\t' || tag[p] == '\r' || tag[p] == '\n')) {
            ++p;
        }
        if (p >= tag.size() || (tag[p] != '"' && tag[p] != '\'')) return false;
        const char quote = tag[p++];
        const std::size_t end = tag.find(quote, p);
        if (end == std::string_view::npos) return false;
        value = tag.substr(p, end - p);
        return true;
    }
    return false;
}

inline void ParseSvgIntrinsicSize(const std::vector<BYTE>& encoded, double& width, double& height) noexcept {
    width = 512.0;
    height = 512.0;
    const std::size_t limit = std::min<std::size_t>(encoded.size(), 32768u);
    std::string head;
    try {
        head.assign(reinterpret_cast<const char*>(encoded.data()), limit);
    } catch (...) {
        return;
    }
    const std::size_t svg = head.find("<svg");
    if (svg == std::string::npos) return;
    const std::size_t close = head.find('>', svg + 4u);
    if (close == std::string::npos) return;
    const std::string_view tag(head.data() + svg, close - svg + 1u);

    double viewWidth = 0.0;
    double viewHeight = 0.0;
    std::string_view viewBox;
    if (ReadSvgAttribute(tag, "viewBox", viewBox)) {
        std::string normalized;
        try {
            normalized.assign(viewBox.data(), viewBox.size());
        } catch (...) {
            return;
        }
        for (char& c : normalized) {
            if (c == ',') c = ' ';
        }
        const char* cursor = normalized.c_str();
        char* end = nullptr;
        double values[4]{};
        bool ok = true;
        for (int i = 0; i < 4; ++i) {
            while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r' || *cursor == '\n') ++cursor;
            values[i] = std::strtod(cursor, &end);
            if (!end || end == cursor || !std::isfinite(values[i])) {
                ok = false;
                break;
            }
            cursor = end;
        }
        if (ok && values[2] > 0.0 && values[3] > 0.0) {
            viewWidth = values[2];
            viewHeight = values[3];
        }
    }

    std::string_view wText;
    std::string_view hText;
    double w = 0.0;
    double h = 0.0;
    const bool haveWidth = ReadSvgAttribute(tag, "width", wText) && ParseSvgNumber(wText, w);
    const bool haveHeight = ReadSvgAttribute(tag, "height", hText) && ParseSvgNumber(hText, h);
    if (haveWidth && haveHeight) {
        width = w;
        height = h;
        return;
    }
    if (haveWidth && viewWidth > 0.0 && viewHeight > 0.0) {
        width = w;
        height = w * viewHeight / viewWidth;
        return;
    }
    if (haveHeight && viewWidth > 0.0 && viewHeight > 0.0) {
        height = h;
        width = h * viewWidth / viewHeight;
        return;
    }
    if (viewWidth > 0.0 && viewHeight > 0.0) {
        width = viewWidth;
        height = viewHeight;
    }
}

inline bool CheckedBgraBytes(UINT width, UINT height, std::size_t& bytes) noexcept {
    bytes = 0u;
    if (width == 0u || height == 0u) return false;
    const std::uint64_t total = static_cast<std::uint64_t>(width) *
        static_cast<std::uint64_t>(height) * 4ull;
    if (total == 0u || total > (std::numeric_limits<std::size_t>::max)()) return false;
    bytes = static_cast<std::size_t>(total);
    return true;
}

inline HRESULT ComputeSvgTargetDimensions(
    double intrinsicWidth,
    double intrinsicHeight,
    UINT maximumEdge,
    UINT fitViewportWidth,
    UINT fitViewportHeight,
    UINT& outWidth,
    UINT& outHeight) noexcept {
    outWidth = 0u;
    outHeight = 0u;
    if (!std::isfinite(intrinsicWidth) || !std::isfinite(intrinsicHeight) ||
        intrinsicWidth <= 0.0 || intrinsicHeight <= 0.0) {
        return E_INVALIDARG;
    }
    const double authoredEdge = std::max(intrinsicWidth, intrinsicHeight);
    UINT targetEdge = 0u;
    if (maximumEdge > 0u) {
        targetEdge = std::clamp<UINT>(maximumEdge, 1u, kSvgHighResMaximumEdge);
    } else {
        const UINT authoredRounded = static_cast<UINT>(
            std::clamp(authoredEdge + 0.5, 1.0, static_cast<double>(kSvgHighResMaximumEdge)));
        const UINT fitEdge = (fitViewportWidth > 0u && fitViewportHeight > 0u)
            ? std::max(fitViewportWidth, fitViewportHeight) : 0u;
        targetEdge = std::clamp<UINT>(
            std::max({authoredRounded, fitEdge, kSvgDefaultInitialMinimumEdge}),
            1u, kSvgHighResMaximumEdge);
    }

    const double scale = authoredEdge > 0.0
        ? static_cast<double>(targetEdge) / authoredEdge : 1.0;
    double targetW = intrinsicWidth * scale;
    double targetH = intrinsicHeight * scale;
    if (maximumEdge > 0u && fitViewportWidth > 0u && fitViewportHeight > 0u) {
        const double fitScale = std::min(
            static_cast<double>(fitViewportWidth) / intrinsicWidth,
            static_cast<double>(fitViewportHeight) / intrinsicHeight);
        if (std::isfinite(fitScale) && fitScale > 0.0 && fitScale < scale) {
            targetW = intrinsicWidth * fitScale;
            targetH = intrinsicHeight * fitScale;
        }
    }
    outWidth = std::max(1u, static_cast<UINT>(std::clamp(targetW + 0.5, 1.0, static_cast<double>(kSvgHighResMaximumEdge))));
    outHeight = std::max(1u, static_cast<UINT>(std::clamp(targetH + 0.5, 1.0, static_cast<double>(kSvgHighResMaximumEdge))));
    return S_OK;
}

inline HRESULT ReadSvgBytes(
    const std::wstring& path,
    std::vector<BYTE>& encoded,
    const std::function<bool()>& shouldCancel) {
    encoded.clear();
    if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    std::error_code ec;
    const auto fileSize = std::filesystem::file_size(std::filesystem::path(path), ec);
    if (ec || fileSize == 0u) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    if (fileSize > kMaxSvgFileBytes || fileSize > UINT_MAX) {
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) return E_ACCESSDENIED;
    encoded.resize(static_cast<std::size_t>(fileSize));
    constexpr std::size_t kChunkBytes = 256u * 1024u;
    std::size_t offset = 0u;
    while (offset < encoded.size()) {
        if (shouldCancel && shouldCancel()) {
            encoded.clear();
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }
        const std::size_t remaining = encoded.size() - offset;
        const std::size_t chunk = std::min(remaining, kChunkBytes);
        stream.read(reinterpret_cast<char*>(encoded.data() + offset), static_cast<std::streamsize>(chunk));
        const std::streamsize got = stream.gcount();
        if (got <= 0) break;
        offset += static_cast<std::size_t>(got);
    }
    encoded.resize(offset);
    if (encoded.empty()) return WINCODEC_ERR_BADIMAGE;
    return S_OK;
}

// Rasterizes an SVG directly through Windows Direct2D (ID2D1DeviceContext5)
// without going through Explorer's Shell thumbnail provider, keeping the
// canvas completely free of baked Explorer format badges and allowing clean
// vector scaling up to kSvgHighResMaximumEdge (4096 px).
inline HRESULT DecodeSvgFile(
    const std::wstring& path,
    std::shared_ptr<DecodedImage>& output,
    UINT maximumEdge = 0u,
    bool sequenceProxy = false,
    const std::function<bool()>& shouldCancel = {},
    UINT fitViewportWidth = 0u,
    UINT fitViewportHeight = 0u) {
    output.reset();
    if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    std::vector<BYTE> encoded;
    HRESULT hr = ReadSvgBytes(path, encoded, shouldCancel);
    if (FAILED(hr)) return hr;
    if (!LooksLikeSvg(encoded)) return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    double intrinsicWidth = 512.0;
    double intrinsicHeight = 512.0;
    ParseSvgIntrinsicSize(encoded, intrinsicWidth, intrinsicHeight);

    UINT width = 0u;
    UINT height = 0u;
    hr = ComputeSvgTargetDimensions(
        intrinsicWidth, intrinsicHeight, maximumEdge,
        fitViewportWidth, fitViewportHeight, width, height);
    if (FAILED(hr)) return hr;

    std::size_t pixelBytes = 0u;
    if (!CheckedBgraBytes(width, height, pixelBytes)) return E_OUTOFMEMORY;

    ID3D11Device* d3dDevice = nullptr;
    ID3D11DeviceContext* d3dContext = nullptr;
    IDXGIDevice* dxgiDevice = nullptr;
    ID2D1Factory1* d2dFactory = nullptr;
    ID2D1Device* d2dDevice = nullptr;
    ID2D1DeviceContext* d2dContextBase = nullptr;
    ID2D1DeviceContext5* d2dContext = nullptr;
    ID2D1Bitmap1* target = nullptr;
    ID2D1Bitmap1* staging = nullptr;
    ID2D1SvgDocument* svg = nullptr;
    IStream* svgStream = nullptr;

    D3D_FEATURE_LEVEL featureLevel{};
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3dDevice, &featureLevel, &d3dContext);
    if (FAILED(hr)) {
        ReleaseCom(d3dContext);
        ReleaseCom(d3dDevice);
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3dDevice, &featureLevel, &d3dContext);
    }
    if (shouldCancel && shouldCancel()) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (SUCCEEDED(hr)) hr = d3dDevice->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
    D2D1_FACTORY_OPTIONS factoryOptions{};
    if (SUCCEEDED(hr)) {
        hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory1), &factoryOptions, reinterpret_cast<void**>(&d2dFactory));
    }
    if (SUCCEEDED(hr)) hr = d2dFactory->CreateDevice(dxgiDevice, &d2dDevice);
    if (SUCCEEDED(hr)) hr = d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContextBase);
    if (SUCCEEDED(hr)) hr = d2dContextBase->QueryInterface(IID_PPV_ARGS(&d2dContext));

    const D2D1_BITMAP_PROPERTIES1 targetProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    if (SUCCEEDED(hr)) {
        hr = d2dContext->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0u, &targetProps, &target);
    }
    if (SUCCEEDED(hr)) {
        svgStream = SHCreateMemStream(encoded.data(), static_cast<UINT>(encoded.size()));
        if (!svgStream) hr = E_OUTOFMEMORY;
    }

    const FLOAT documentWidth = static_cast<FLOAT>(std::clamp(intrinsicWidth, 1.0, 16384.0));
    const FLOAT documentHeight = static_cast<FLOAT>(std::clamp(intrinsicHeight, 1.0, 16384.0));
    if (SUCCEEDED(hr)) {
        hr = d2dContext->CreateSvgDocument(
            svgStream, D2D1::SizeF(documentWidth, documentHeight), &svg);
    }
    if (shouldCancel && shouldCancel()) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (SUCCEEDED(hr)) {
        const FLOAT fitScale = std::min(
            static_cast<FLOAT>(width) / documentWidth,
            static_cast<FLOAT>(height) / documentHeight);
        const FLOAT drawnWidth = documentWidth * fitScale;
        const FLOAT drawnHeight = documentHeight * fitScale;
        const FLOAT offsetX = (static_cast<FLOAT>(width) - drawnWidth) * 0.5f;
        const FLOAT offsetY = (static_cast<FLOAT>(height) - drawnHeight) * 0.5f;
        d2dContext->SetTarget(target);
        d2dContext->SetTransform(
            D2D1::Matrix3x2F::Scale(fitScale, fitScale) *
            D2D1::Matrix3x2F::Translation(offsetX, offsetY));
        d2dContext->BeginDraw();
        d2dContext->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        d2dContext->DrawSvgDocument(svg);
        hr = d2dContext->EndDraw();
        d2dContext->SetTarget(nullptr);
    }

    const D2D1_BITMAP_PROPERTIES1 stagingProps = D2D1::BitmapProperties1(
        static_cast<D2D1_BITMAP_OPTIONS>(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW),
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    if (SUCCEEDED(hr)) {
        hr = d2dContext->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0u, &stagingProps, &staging);
    }
    if (SUCCEEDED(hr)) hr = staging->CopyFromBitmap(nullptr, target, nullptr);

    D2D1_MAPPED_RECT mapped{};
    bool mappedOk = false;
    if (SUCCEEDED(hr)) {
        hr = staging->Map(D2D1_MAP_OPTIONS_READ, &mapped);
        mappedOk = SUCCEEDED(hr);
    }

    std::shared_ptr<DecodedImage> image;
    if (SUCCEEDED(hr)) {
        image = std::make_shared<DecodedImage>();
        image->width = width;
        image->height = height;
        image->sourceWidth = std::max(1u, static_cast<UINT>(std::clamp(intrinsicWidth + 0.5, 1.0, 65535.0)));
        image->sourceHeight = std::max(1u, static_cast<UINT>(std::clamp(intrinsicHeight + 0.5, 1.0, 65535.0)));
        image->sourceGeometryVerified = false;
        image->sequenceProxy = sequenceProxy;
        const UINT decodedEdge = std::max(width, height);
        image->displayProxy = decodedEdge < kSvgHighResMaximumEdge;
        image->maximumDecodedEdge = image->displayProxy ? decodedEdge : 0u;
        try {
            image->srgbPixels.resize(pixelBytes);
            const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
            for (UINT y = 0u; y < height; ++y) {
                std::memcpy(image->srgbPixels.data() + static_cast<std::size_t>(y) * rowBytes,
                    mapped.bits + static_cast<std::size_t>(y) * mapped.pitch, rowBytes);
            }
        } catch (...) {
            hr = E_OUTOFMEMORY;
            image.reset();
        }
    }
    if (mappedOk) staging->Unmap();

    ReleaseCom(svgStream);
    ReleaseCom(svg);
    ReleaseCom(staging);
    ReleaseCom(target);
    ReleaseCom(d2dContext);
    ReleaseCom(d2dContextBase);
    ReleaseCom(d2dDevice);
    ReleaseCom(d2dFactory);
    ReleaseCom(dxgiDevice);
    ReleaseCom(d3dContext);
    ReleaseCom(d3dDevice);

    if (FAILED(hr) || !image || image->srgbPixels.empty()) {
        return FAILED(hr) ? hr : WINCODEC_ERR_BADIMAGE;
    }
    output = std::move(image);
    return S_OK;
}

}  // namespace svg_decode
}  // namespace fasticc
