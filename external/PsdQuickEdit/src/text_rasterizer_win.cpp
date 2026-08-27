#include "text_rasterizer_win.h"

#include <windows.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite_1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

namespace textraster {
namespace {

[[noreturn]] void Fail(const char* text) {
    throw std::runtime_error(text);
}

void Check(HRESULT hr, const char* text) {
    if (FAILED(hr)) Fail(text);
}

ComPtr<IWICImagingFactory> CreateWicFactory() {
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        hr = CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory));
    }
    Check(hr, "Cannot create Windows Imaging Component factory.");
    return factory;
}

} // namespace

Result Rasterize(const Request& req) {
    if (req.text.empty()) Fail("Cannot rasterize empty text.");
    if (req.family_name.empty()) Fail("Cannot rasterize text without a Windows font family.");
    if (!(req.font_size > 0.0f) || !std::isfinite(req.font_size)) Fail("Invalid PSD font size.");

    ComPtr<IDWriteFactory> dwrite;
    Check(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())),
        "DWriteCreateFactory failed while rasterizing text.");

    DWRITE_FONT_WEIGHT weight = req.weight;
    if (req.faux_bold && weight < DWRITE_FONT_WEIGHT_BOLD) weight = DWRITE_FONT_WEIGHT_BOLD;
    DWRITE_FONT_STYLE style = req.faux_italic ? DWRITE_FONT_STYLE_ITALIC : req.style;

    ComPtr<IDWriteTextFormat> format;
    Check(dwrite->CreateTextFormat(
        req.family_name.c_str(), nullptr, weight, style, req.stretch,
        req.font_size, L"", &format),
        "DirectWrite could not create a text format for the PSD font.");
    format->SetWordWrapping(req.word_wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(req.alignment);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    if (req.use_custom_line_spacing && req.line_spacing > 0.01f && std::isfinite(req.line_spacing)) {
        // Photoshop's explicit Leading is baseline-to-baseline. DirectWrite's
        // UNIFORM line spacing uses the same conceptual distance. Baseline is
        // kept near the font's natural ascent instead of guessing a fixed ratio.
        const float baseline = std::min(req.line_spacing, std::max(req.font_size, req.line_spacing * 0.82f));
        Check(format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, req.line_spacing, baseline),
              "DirectWrite could not apply Photoshop leading.");
    }

    const float estimate = std::max(
        4096.0f,
        static_cast<float>(req.text.size()) * req.font_size * 2.5f + req.font_size * 8.0f);
    const float naturalWidth = std::min(60000.0f, estimate);
    const float layoutWidth = req.word_wrap
        ? std::clamp(req.layout_width, 1.0f, 60000.0f)
        : naturalWidth;
    const float layoutHeight = req.word_wrap
        ? std::clamp(req.layout_height, req.font_size, 60000.0f)
        : 60000.0f;

    ComPtr<IDWriteTextLayout> layout;
    Check(dwrite->CreateTextLayout(
        req.text.data(), static_cast<UINT32>(req.text.size()), format.Get(),
        layoutWidth, layoutHeight, &layout),
        "DirectWrite could not create the PSD text layout.");

    if (req.underline || req.strikethrough) {
        const DWRITE_TEXT_RANGE range{0, static_cast<UINT32>(req.text.size())};
        if (req.underline) {
            Check(layout->SetUnderline(TRUE, range),
                  "DirectWrite could not apply Photoshop underline.");
        }
        if (req.strikethrough) {
            Check(layout->SetStrikethrough(TRUE, range),
                  "DirectWrite could not apply Photoshop strikethrough.");
        }
    }

    if (std::fabs(req.tracking) > 0.0001f) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1))) {
            const float spacing = req.font_size * req.tracking / 1000.0f;
            const DWRITE_TEXT_RANGE range{0, static_cast<UINT32>(req.text.size())};
            layout1->SetCharacterSpacing(0.0f, spacing, 0.0f, range);
        }
    }

    DWRITE_TEXT_METRICS metrics{};
    Check(layout->GetMetrics(&metrics), "DirectWrite could not measure the PSD text layout.");

    const float sx = (req.horizontal_scale > 0.01f && std::isfinite(req.horizontal_scale))
        ? req.horizontal_scale : 1.0f;
    const float sy = (req.vertical_scale > 0.01f && std::isfinite(req.vertical_scale))
        ? req.vertical_scale : 1.0f;
    const int margin = std::max(32, static_cast<int>(std::ceil(req.font_size * 2.0f)));
    const int width = static_cast<int>(std::ceil(
        std::max(metrics.widthIncludingTrailingWhitespace, req.font_size) * sx + margin * 2.0f + req.font_size * 2.0f));
    const int height = static_cast<int>(std::ceil(
        std::max(metrics.height, req.font_size) * sy + margin * 2.0f + req.font_size * 2.0f));
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535) {
        Fail("Rasterized PSD text would exceed the demo bitmap limit.");
    }

    auto wic = CreateWicFactory();
    ComPtr<IWICBitmap> bitmap;
    Check(wic->CreateBitmap(
        static_cast<UINT>(width), static_cast<UINT>(height),
        GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap),
        "WIC could not create the text raster bitmap.");

    ComPtr<ID2D1Factory> d2d;
    Check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()),
          "D2D1CreateFactory failed while rasterizing text.");

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    ComPtr<ID2D1RenderTarget> rt;
    Check(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), props, &rt),
          "Direct2D could not create the WIC text render target.");
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    ComPtr<ID2D1SolidColorBrush> brush;
    Check(rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush),
          "Direct2D could not create the text brush.");

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    const D2D1_MATRIX_3X2_F transform{
        sx, 0.0f,
        0.0f, sy,
        static_cast<float>(margin), static_cast<float>(margin)
    };
    rt->SetTransform(transform);
    rt->DrawTextLayout(D2D1::Point2F(0.0f, 0.0f), layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
    Check(rt->EndDraw(), "Direct2D failed while drawing the PSD text layer.");

    WICRect rect{0, 0, width, height};
    ComPtr<IWICBitmapLock> lock;
    Check(bitmap->Lock(&rect, WICBitmapLockRead, &lock), "WIC could not lock the rendered text bitmap.");
    UINT stride = 0;
    UINT bufferSize = 0;
    BYTE* buffer = nullptr;
    Check(lock->GetStride(&stride), "WIC could not return the rendered text stride.");
    Check(lock->GetDataPointer(&bufferSize, &buffer), "WIC could not return rendered text pixels.");

    int x0 = width, y0 = height, x1 = -1, y1 = -1;
    for (int y = 0; y < height; ++y) {
        const BYTE* row = buffer + static_cast<std::size_t>(y) * stride;
        for (int x = 0; x < width; ++x) {
            if (row[static_cast<std::size_t>(x) * 4u + 3u] == 0) continue;
            x0 = std::min(x0, x); y0 = std::min(y0, y);
            x1 = std::max(x1, x); y1 = std::max(y1, y);
        }
    }
    if (x1 < x0 || y1 < y0) Fail("DirectWrite produced an empty text raster.");

    const int inkX0 = x0, inkY0 = y0, inkX1 = x1 + 1, inkY1 = y1 + 1;
    constexpr int kPad = 3;
    x0 = std::max(0, x0 - kPad);
    y0 = std::max(0, y0 - kPad);
    x1 = std::min(width, x1 + 1 + kPad);
    y1 = std::min(height, y1 + 1 + kPad);

    Result result;
    result.line_count = std::max<UINT32>(1u, metrics.lineCount);
    result.local_crop_left = x0 - margin;
    result.local_crop_top = y0 - margin;
    result.local_crop_right = x1 - margin;
    result.local_crop_bottom = y1 - margin;
    result.local_ink_left = inkX0 - margin;
    result.local_ink_top = inkY0 - margin;
    result.local_ink_right = inkX1 - margin;
    result.local_ink_bottom = inkY1 - margin;

    const int outW = x1 - x0;
    const int outH = y1 - y0;
    result.alpha.resize(static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH));
    for (int y = 0; y < outH; ++y) {
        const BYTE* row = buffer + static_cast<std::size_t>(y + y0) * stride;
        for (int x = 0; x < outW; ++x) {
            result.alpha[static_cast<std::size_t>(y) * outW + x] =
                row[static_cast<std::size_t>(x + x0) * 4u + 3u];
        }
    }
    return result;
}

} // namespace textraster
