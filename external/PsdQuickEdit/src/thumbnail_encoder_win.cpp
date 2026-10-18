#include "thumbnail_encoder_win.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <objidl.h>
#include <propidl.h>

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
struct ComApartment {
    bool owned = false;
    ~ComApartment() { if (owned) CoUninitialize(); }
};
void CheckHr(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(what);
}
}

std::vector<uint8_t> EncodeJpegRgbWic(
    const std::vector<uint8_t>& rgb,
    uint32_t width,
    uint32_t height) {
    if (width == 0 || height == 0 ||
        rgb.size() != static_cast<size_t>(width) * height * 3u) {
        throw std::runtime_error("Invalid RGB thumbnail buffer.");
    }

    HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ComApartment apartment{SUCCEEDED(initHr)};
    if (FAILED(initHr) && initHr != RPC_E_CHANGED_MODE) {
        CheckHr(initHr, "CoInitializeEx failed.");
    }

    try {
        ComPtr<IWICImagingFactory> factory;
        CheckHr(CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory)), "Cannot create WIC imaging factory.");

        ComPtr<IStream> stream;
        CheckHr(CreateStreamOnHGlobal(nullptr, TRUE, &stream),
                "Cannot create in-memory JPEG stream.");

        ComPtr<IWICBitmapEncoder> encoder;
        CheckHr(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder),
                "Cannot create WIC JPEG encoder.");
        CheckHr(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache),
                "Cannot initialize WIC JPEG encoder.");

        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> props;
        CheckHr(encoder->CreateNewFrame(&frame, &props),
                "Cannot create WIC JPEG frame.");

        if (props) {
            PROPBAG2 option{};
            option.pstrName = const_cast<wchar_t*>(L"ImageQuality");
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_R4;
            value.fltVal = 0.88f;
            (void)props->Write(1, &option, &value);
            VariantClear(&value);
        }

        CheckHr(frame->Initialize(props.Get()), "Cannot initialize JPEG frame.");
        CheckHr(frame->SetSize(width, height), "Cannot set JPEG size.");

        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        CheckHr(frame->SetPixelFormat(&format), "Cannot set JPEG pixel format.");
        if (format != GUID_WICPixelFormat24bppBGR) {
            throw std::runtime_error("WIC JPEG encoder rejected 24bpp BGR.");
        }

        std::vector<uint8_t> bgr(rgb.size());
        for (size_t i = 0; i < rgb.size(); i += 3) {
            bgr[i + 0] = rgb[i + 2];
            bgr[i + 1] = rgb[i + 1];
            bgr[i + 2] = rgb[i + 0];
        }
        const UINT stride = width * 3u;
        CheckHr(frame->WritePixels(
            height, stride, static_cast<UINT>(bgr.size()), bgr.data()),
            "Cannot write JPEG pixels.");
        CheckHr(frame->Commit(), "Cannot commit JPEG frame.");
        CheckHr(encoder->Commit(), "Cannot commit JPEG encoder.");

        HGLOBAL hglobal = nullptr;
        CheckHr(GetHGlobalFromStream(stream.Get(), &hglobal),
                "Cannot access encoded JPEG bytes.");
        const SIZE_T size = GlobalSize(hglobal);
        const void* ptr = GlobalLock(hglobal);
        if (!ptr || size == 0) {
            if (ptr) GlobalUnlock(hglobal);
            throw std::runtime_error("Encoded JPEG stream is empty.");
        }

        std::vector<uint8_t> out(
            static_cast<const uint8_t*>(ptr),
            static_cast<const uint8_t*>(ptr) + size);
        GlobalUnlock(hglobal);

        return out;
    } catch (...) {
        throw;
    }
}

void SaveRgbImageWic(
    const std::filesystem::path& path,
    const std::vector<uint8_t>& rgb,
    uint32_t width,
    uint32_t height,
    float jpegQuality) {
    if (width == 0 || height == 0 ||
        rgb.size() != static_cast<size_t>(width) * height * 3u) {
        throw std::runtime_error("Invalid RGB export buffer.");
    }

    HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ComApartment apartment{SUCCEEDED(initHr)};
    if (FAILED(initHr) && initHr != RPC_E_CHANGED_MODE) {
        CheckHr(initHr, "CoInitializeEx failed.");
    }

    try {
        ComPtr<IWICImagingFactory> factory;
        CheckHr(CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory)), "Cannot create WIC imaging factory.");

        const auto ext = path.extension().wstring();
        const bool jpeg = _wcsicmp(ext.c_str(), L".jpg") == 0 ||
                          _wcsicmp(ext.c_str(), L".jpeg") == 0;
        const bool tiff = _wcsicmp(ext.c_str(), L".tif") == 0 ||
                          _wcsicmp(ext.c_str(), L".tiff") == 0;
        const GUID container = jpeg ? GUID_ContainerFormatJpeg :
                               (tiff ? GUID_ContainerFormatTiff : GUID_ContainerFormatPng);

        ComPtr<IWICStream> stream;
        CheckHr(factory->CreateStream(&stream), "Cannot create WIC output stream.");
        CheckHr(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE),
                "Cannot open image export file.");

        ComPtr<IWICBitmapEncoder> encoder;
        CheckHr(factory->CreateEncoder(container, nullptr, &encoder),
                "Cannot create WIC image encoder.");
        CheckHr(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache),
                "Cannot initialize WIC image encoder.");

        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> props;
        CheckHr(encoder->CreateNewFrame(&frame, &props),
                "Cannot create WIC image frame.");
        if (jpeg && props) {
            PROPBAG2 option{};
            option.pstrName = const_cast<wchar_t*>(L"ImageQuality");
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_R4;
            value.fltVal = std::clamp(jpegQuality, 0.1f, 1.0f);
            (void)props->Write(1, &option, &value);
            VariantClear(&value);
        }

        CheckHr(frame->Initialize(props.Get()), "Cannot initialize WIC image frame.");
        CheckHr(frame->SetSize(width, height), "Cannot set export image size.");
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        CheckHr(frame->SetPixelFormat(&format), "Cannot set export pixel format.");
        if (format != GUID_WICPixelFormat24bppBGR) {
            throw std::runtime_error("WIC encoder rejected 24bpp BGR.");
        }

        std::vector<uint8_t> bgr(rgb.size());
        for (size_t i = 0; i < rgb.size(); i += 3) {
            bgr[i + 0] = rgb[i + 2];
            bgr[i + 1] = rgb[i + 1];
            bgr[i + 2] = rgb[i + 0];
        }
        const UINT stride = width * 3u;
        CheckHr(frame->WritePixels(height, stride, static_cast<UINT>(bgr.size()), bgr.data()),
                "Cannot write export image pixels.");
        CheckHr(frame->Commit(), "Cannot commit export image frame.");
        CheckHr(encoder->Commit(), "Cannot commit export image.");
        CheckHr(stream->Commit(STGC_DEFAULT), "Cannot commit export image stream.");
    } catch (...) {
        throw;
    }
}


void SaveRgbaImageWic(
    const std::filesystem::path& path,
    const std::vector<uint8_t>& rgb,
    const std::vector<uint8_t>& alpha,
    uint32_t width,
    uint32_t height,
    float jpegQuality) {
    if (width == 0 || height == 0 ||
        rgb.size() != static_cast<size_t>(width) * height * 3u ||
        alpha.size() != static_cast<size_t>(width) * height) {
        throw std::runtime_error("Invalid RGBA export buffer.");
    }

    HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ComApartment apartment{SUCCEEDED(initHr)};
    if (FAILED(initHr) && initHr != RPC_E_CHANGED_MODE) {
        CheckHr(initHr, "CoInitializeEx failed.");
    }

    try {
        ComPtr<IWICImagingFactory> factory;
        CheckHr(CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory)), "Cannot create WIC imaging factory.");

        const auto ext = path.extension().wstring();
        const bool jpeg = _wcsicmp(ext.c_str(), L".jpg") == 0 ||
                          _wcsicmp(ext.c_str(), L".jpeg") == 0;
        const bool tiff = _wcsicmp(ext.c_str(), L".tif") == 0 ||
                          _wcsicmp(ext.c_str(), L".tiff") == 0;
        const GUID container = jpeg ? GUID_ContainerFormatJpeg :
                               (tiff ? GUID_ContainerFormatTiff : GUID_ContainerFormatPng);

        ComPtr<IWICStream> stream;
        CheckHr(factory->CreateStream(&stream), "Cannot create WIC output stream.");
        CheckHr(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE),
                "Cannot open image export file.");

        ComPtr<IWICBitmapEncoder> encoder;
        CheckHr(factory->CreateEncoder(container, nullptr, &encoder),
                "Cannot create WIC image encoder.");
        CheckHr(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache),
                "Cannot initialize WIC image encoder.");

        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> props;
        CheckHr(encoder->CreateNewFrame(&frame, &props),
                "Cannot create WIC image frame.");
        if (jpeg && props) {
            PROPBAG2 option{};
            option.pstrName = const_cast<wchar_t*>(L"ImageQuality");
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_R4;
            value.fltVal = std::clamp(jpegQuality, 0.1f, 1.0f);
            (void)props->Write(1, &option, &value);
            VariantClear(&value);
        }

        CheckHr(frame->Initialize(props.Get()), "Cannot initialize WIC image frame.");
        CheckHr(frame->SetSize(width, height), "Cannot set export image size.");

        if (jpeg) {
            // JPEG has no alpha: flatten transparency onto white deliberately.
            WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
            CheckHr(frame->SetPixelFormat(&format), "Cannot set JPEG export pixel format.");
            if (format != GUID_WICPixelFormat24bppBGR) {
                throw std::runtime_error("WIC encoder rejected 24bpp BGR.");
            }
            std::vector<uint8_t> bgr(static_cast<size_t>(width) * height * 3u);
            for (size_t px = 0; px < alpha.size(); ++px) {
                const uint32_t a = alpha[px];
                const size_t s = px * 3u;
                const size_t d = s;
                auto overWhite = [&](uint8_t c) -> uint8_t {
                    return static_cast<uint8_t>((static_cast<uint32_t>(c) * a + 255u * (255u - a) + 127u) / 255u);
                };
                bgr[d + 0] = overWhite(rgb[s + 2]);
                bgr[d + 1] = overWhite(rgb[s + 1]);
                bgr[d + 2] = overWhite(rgb[s + 0]);
            }
            const UINT stride = width * 3u;
            CheckHr(frame->WritePixels(height, stride, static_cast<UINT>(bgr.size()), bgr.data()),
                    "Cannot write JPEG export pixels.");
        } else {
            WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
            CheckHr(frame->SetPixelFormat(&format), "Cannot set alpha-capable export pixel format.");
            if (format != GUID_WICPixelFormat32bppBGRA) {
                throw std::runtime_error("WIC encoder rejected 32bpp BGRA.");
            }
            std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u);
            for (size_t px = 0; px < alpha.size(); ++px) {
                const size_t s = px * 3u;
                const size_t d = px * 4u;
                bgra[d + 0] = rgb[s + 2];
                bgra[d + 1] = rgb[s + 1];
                bgra[d + 2] = rgb[s + 0];
                bgra[d + 3] = alpha[px];
            }
            const UINT stride = width * 4u;
            CheckHr(frame->WritePixels(height, stride, static_cast<UINT>(bgra.size()), bgra.data()),
                    "Cannot write alpha-capable export pixels.");
        }

        CheckHr(frame->Commit(), "Cannot commit image export frame.");
        CheckHr(encoder->Commit(), "Cannot commit image export.");
        CheckHr(stream->Commit(STGC_DEFAULT), "Cannot commit image export stream.");
    } catch (...) {
        throw;
    }
}
