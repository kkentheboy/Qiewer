#include "image_replace_win.h"
#include <array>

#include <windows.h>
#include <wincodec.h>
#include <objidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

void CheckHr(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(what);
}

struct CoInit {
    bool uninit = false;
    CoInit() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(hr)) uninit = true;
        else if (hr != RPC_E_CHANGED_MODE) CheckHr(hr, "CoInitializeEx failed.");
    }
    ~CoInit() { if (uninit) CoUninitialize(); }
};

std::vector<uint8_t> DecodeRgba(
    const std::filesystem::path& path,
    uint32_t& width,
    uint32_t& height) {
    CoInit co;
    ComPtr<IWICImagingFactory> factory;
    CheckHr(CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory)), "Cannot create WIC imaging factory.");

    ComPtr<IWICBitmapDecoder> decoder;
    CheckHr(factory->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder),
        "Cannot decode the replacement image. Supported formats depend on Windows WIC codecs.");

    ComPtr<IWICBitmapFrameDecode> frame;
    CheckHr(decoder->GetFrame(0, &frame), "Cannot read replacement image frame.");
    UINT w = 0, h = 0;
    CheckHr(frame->GetSize(&w, &h), "Cannot read replacement image dimensions.");
    if (w == 0 || h == 0) throw std::runtime_error("Replacement image has zero size.");
    const uint64_t pixels = static_cast<uint64_t>(w) * h;
    if (pixels > 100000000ull) {
        throw std::runtime_error("Replacement image is too large for this demo (>100 million pixels).");
    }

    ComPtr<IWICFormatConverter> converter;
    CheckHr(factory->CreateFormatConverter(&converter), "Cannot create WIC format converter.");
    CheckHr(converter->Initialize(
        frame.Get(), GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom),
        "Cannot convert replacement image to RGBA.");

    std::vector<uint8_t> rgba(static_cast<size_t>(pixels) * 4u);
    const UINT stride = w * 4u;
    CheckHr(converter->CopyPixels(nullptr, stride, static_cast<UINT>(rgba.size()), rgba.data()),
            "Cannot read replacement image pixels.");
    width = w;
    height = h;
    return rgba;
}

struct PremulPixel {
    double r = 0, g = 0, b = 0, a = 0;
};

PremulPixel SampleBilinear(
    const std::vector<uint8_t>& src,
    uint32_t sw,
    uint32_t sh,
    double x,
    double y) {
    x = std::clamp(x, 0.0, static_cast<double>(sw - 1));
    y = std::clamp(y, 0.0, static_cast<double>(sh - 1));
    const int x0 = static_cast<int>(std::floor(x));
    const int y0 = static_cast<int>(std::floor(y));
    const int x1 = std::min<int>(x0 + 1, static_cast<int>(sw) - 1);
    const int y1 = std::min<int>(y0 + 1, static_cast<int>(sh) - 1);
    const double fx = x - x0;
    const double fy = y - y0;

    auto load = [&](int px, int py) {
        const size_t i = (static_cast<size_t>(py) * sw + static_cast<size_t>(px)) * 4u;
        const double a = src[i + 3] / 255.0;
        return PremulPixel{
            (src[i + 0] / 255.0) * a,
            (src[i + 1] / 255.0) * a,
            (src[i + 2] / 255.0) * a,
            a
        };
    };
    const auto p00 = load(x0, y0);
    const auto p10 = load(x1, y0);
    const auto p01 = load(x0, y1);
    const auto p11 = load(x1, y1);
    auto mix = [&](double a00, double a10, double a01, double a11) {
        const double top = a00 + (a10 - a00) * fx;
        const double bot = a01 + (a11 - a01) * fx;
        return top + (bot - top) * fy;
    };
    return {
        mix(p00.r, p10.r, p01.r, p11.r),
        mix(p00.g, p10.g, p01.g, p11.g),
        mix(p00.b, p10.b, p01.b, p11.b),
        mix(p00.a, p10.a, p01.a, p11.a)
    };
}

psdtext::ImageRaster ResizeToTarget(
    const std::vector<uint8_t>& src,
    uint32_t sw,
    uint32_t sh,
    uint32_t tw,
    uint32_t th,
    const ImageTransform& transform,
    const std::atomic<uint64_t>* generation,
    uint64_t expectedGeneration) {
    const ImageFitMode mode = transform.fit_mode;
    auto cancelled = [&]() {
        return generation && generation->load(std::memory_order_relaxed) != expectedGeneration;
    };
    if (cancelled()) return {};
    if (tw == 0 || th == 0) throw std::runtime_error("Target PSD layer has zero size.");
    const uint64_t pixels = static_cast<uint64_t>(tw) * th;
    if (pixels > 100000000ull) throw std::runtime_error("Target PSD layer is too large to replace safely.");

    psdtext::ImageRaster out;
    out.width = tw;
    out.height = th;
    out.rgba.assign(static_cast<size_t>(pixels) * 4u, 0);

    const ImagePlacement placement = ResolveImagePlacement(
        static_cast<double>(sw), static_cast<double>(sh),
        static_cast<double>(tw), static_cast<double>(th), mode,
        transform.scale, transform.offset_x, transform.offset_y);
    const double drawW = placement.width;
    const double drawH = placement.height;
    const double offsetX = placement.offset_x;
    const double offsetY = placement.offset_y;

    const double rotation = std::remainder(transform.rotation_degrees, 360.0);
    if (std::fabs(rotation) > 1e-7) {
        const double radians = rotation * 3.14159265358979323846 / 180.0;
        const double c = std::cos(radians);
        const double s = std::sin(radians);
        const double cx = offsetX + drawW * 0.5;
        const double cy = offsetY + drawH * 0.5;
        for (uint32_t y = 0; y < th; ++y) {
            if (cancelled()) return {};
            uint8_t* dst = out.rgba.data() + static_cast<size_t>(y) * tw * 4u;
            for (uint32_t x = 0; x < tw; ++x) {
                const double dx = static_cast<double>(x) + 0.5 - cx;
                const double dy = static_cast<double>(y) + 0.5 - cy;
                // Inverse clockwise rotation maps target pixel centres back into
                // the unrotated content rectangle.
                const double ux = c * dx + s * dy + drawW * 0.5;
                const double uy = -s * dx + c * dy + drawH * 0.5;
                if (ux < 0.0 || uy < 0.0 || ux >= drawW || uy >= drawH) continue;
                const double sx = (ux * sw / drawW) - 0.5;
                const double sy = (uy * sh / drawH) - 0.5;
                const PremulPixel px = SampleBilinear(src, sw, sh, sx, sy);
                const size_t d = static_cast<size_t>(x) * 4u;
                const double a = std::clamp(px.a, 0.0, 1.0);
                dst[d + 3] = static_cast<uint8_t>(std::clamp(std::lround(a * 255.0), 0l, 255l));
                if (a <= 1e-8) continue;
                dst[d + 0] = static_cast<uint8_t>(std::clamp(std::lround((px.r / a) * 255.0), 0l, 255l));
                dst[d + 1] = static_cast<uint8_t>(std::clamp(std::lround((px.g / a) * 255.0), 0l, 255l));
                dst[d + 2] = static_cast<uint8_t>(std::clamp(std::lround((px.b / a) * 255.0), 0l, 255l));
            }
        }
        return out;
    }

    // Only pixel centres that lie inside the transformed source rectangle can
    // become non-transparent. The old implementation scanned the entire target
    // and rejected letterbox/out-of-frame pixels one at a time. On Contain or
    // large pan offsets that could waste most of the loop.
    auto clampBound = [](double v, int maximum) -> int {
        if (v <= 0.0) return 0;
        if (v >= static_cast<double>(maximum)) return maximum;
        return static_cast<int>(v);
    };
    // Use a one-pixel conservative margin, then keep the original per-centre
    // inside test. This avoids floating-point boundary changes while still
    // skipping the vast transparent area outside a panned/Contained source.
    const int xBegin = clampBound(std::floor(offsetX - 1.5), static_cast<int>(tw));
    const int yBegin = clampBound(std::floor(offsetY - 1.5), static_cast<int>(th));
    const int xEnd = clampBound(std::ceil(offsetX + drawW + 0.5), static_cast<int>(tw));
    const int yEnd = clampBound(std::ceil(offsetY + drawH + 0.5), static_cast<int>(th));
    if (xBegin >= xEnd || yBegin >= yEnd) return out;

    struct XSample {
        uint32_t x0 = 0;
        uint32_t x1 = 0;
        double fx = 0.0;
        bool valid = false;
    };
    std::vector<XSample> xmap(static_cast<size_t>(xEnd - xBegin));
    for (int x = xBegin; x < xEnd; ++x) {
        const double dx = static_cast<double>(x) + 0.5 - offsetX;
        if (dx < 0.0 || dx >= drawW) continue;
        double sx = (dx * sw / drawW) - 0.5;
        sx = std::clamp(sx, 0.0, static_cast<double>(sw - 1));
        const int x0 = static_cast<int>(std::floor(sx));
        XSample& m = xmap[static_cast<size_t>(x - xBegin)];
        m.x0 = static_cast<uint32_t>(x0);
        m.x1 = static_cast<uint32_t>(std::min<int>(x0 + 1, static_cast<int>(sw) - 1));
        m.fx = sx - x0;
        m.valid = true;
    }

    auto mix2d = [](double p00, double p10, double p01, double p11,
                    double fx, double fy) -> double {
        const double top = p00 + (p10 - p00) * fx;
        const double bot = p01 + (p11 - p01) * fx;
        return top + (bot - top) * fy;
    };

    // X sampling coordinates/weights are invariant for every row. Precompute
    // them once; Y floor/clamp is now once per row instead of once per pixel.
    // The interpolation remains premultiplied-alpha and uses the same equations
    // and lround behaviour as SampleBilinear(), so visual/save semantics stay
    // unchanged while exact preview/save replacement becomes substantially
    // cheaper on large Smart Objects.
    for (int y = yBegin; y < yEnd; ++y) {
        if (cancelled()) return {};
        const double dy = static_cast<double>(y) + 0.5 - offsetY;
        if (dy < 0.0 || dy >= drawH) continue;
        double sy = (dy * sh / drawH) - 0.5;
        sy = std::clamp(sy, 0.0, static_cast<double>(sh - 1));
        const int y0 = static_cast<int>(std::floor(sy));
        const int y1 = std::min<int>(y0 + 1, static_cast<int>(sh) - 1);
        const double fy = sy - y0;
        const size_t row0 = static_cast<size_t>(y0) * sw * 4u;
        const size_t row1 = static_cast<size_t>(y1) * sw * 4u;
        uint8_t* dst = out.rgba.data() + static_cast<size_t>(y) * tw * 4u;

        for (int x = xBegin; x < xEnd; ++x) {
            const XSample& xm = xmap[static_cast<size_t>(x - xBegin)];
            if (!xm.valid) continue;
            const size_t i00 = row0 + static_cast<size_t>(xm.x0) * 4u;
            const size_t i10 = row0 + static_cast<size_t>(xm.x1) * 4u;
            const size_t i01 = row1 + static_cast<size_t>(xm.x0) * 4u;
            const size_t i11 = row1 + static_cast<size_t>(xm.x1) * 4u;

            const double a00 = src[i00 + 3] / 255.0;
            const double a10 = src[i10 + 3] / 255.0;
            const double a01 = src[i01 + 3] / 255.0;
            const double a11 = src[i11 + 3] / 255.0;
            const double a = std::clamp(
                mix2d(a00, a10, a01, a11, xm.fx, fy), 0.0, 1.0);
            const size_t d = static_cast<size_t>(x) * 4u;
            dst[d + 3] = static_cast<uint8_t>(
                std::clamp(std::lround(a * 255.0), 0l, 255l));
            if (a <= 1e-8) continue;

            for (size_t c = 0; c < 3; ++c) {
                const double p00 = (src[i00 + c] / 255.0) * a00;
                const double p10 = (src[i10 + c] / 255.0) * a10;
                const double p01 = (src[i01 + c] / 255.0) * a01;
                const double p11 = (src[i11 + c] / 255.0) * a11;
                const double premul = mix2d(p00, p10, p01, p11, xm.fx, fy);
                dst[d + c] = static_cast<uint8_t>(std::clamp(
                    std::lround((premul / a) * 255.0), 0l, 255l));
            }
        }
    }
    return out;
}

uint16_t ReadBe16(const std::vector<uint8_t>& d, size_t p) {
    if (p > d.size() || d.size() - p < 2u) throw std::runtime_error("PSD thumbnail resource is truncated.");
    return static_cast<uint16_t>((static_cast<uint16_t>(d[p]) << 8) | d[p + 1]);
}

uint32_t ReadBe32(const std::vector<uint8_t>& d, size_t p) {
    if (p > d.size() || d.size() - p < 4u) throw std::runtime_error("PSD thumbnail resource is truncated.");
    return (static_cast<uint32_t>(d[p]) << 24) |
           (static_cast<uint32_t>(d[p + 1]) << 16) |
           (static_cast<uint32_t>(d[p + 2]) << 8) |
           static_cast<uint32_t>(d[p + 3]);
}

bool ReadExact(std::ifstream& f, void* data, std::size_t size) {
    if (size == 0u) return true;
    if (size > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) return false;
    f.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(size));
    return static_cast<std::size_t>(f.gcount()) == size;
}

uint32_t ReadBe32Raw(const std::array<uint8_t, 4>& bytes) noexcept {
    return (static_cast<uint32_t>(bytes[0]) << 24) |
           (static_cast<uint32_t>(bytes[1]) << 16) |
           (static_cast<uint32_t>(bytes[2]) << 8) |
           static_cast<uint32_t>(bytes[3]);
}

std::optional<std::vector<uint8_t>> ExtractPhotoshopThumbnailJpeg(
    const std::filesystem::path& path,
    std::string& note) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Cannot open PSD while reading embedded thumbnail.");

    std::array<uint8_t, 30> header{};
    if (!ReadExact(f, header.data(), header.size()) || std::memcmp(header.data(), "8BPS", 4) != 0) {
        note = "not a PSD/PSB file";
        return std::nullopt;
    }
    const uint32_t colorLen = ReadBe32Raw({header[26], header[27], header[28], header[29]});
    f.seekg(static_cast<std::streamoff>(colorLen), std::ios::cur);
    if (!f) { note = "truncated color-mode section"; return std::nullopt; }

    std::array<uint8_t, 4> lenBytes{};
    if (!ReadExact(f, lenBytes.data(), lenBytes.size())) {
        note = "truncated image-resource length";
        return std::nullopt;
    }
    const uint32_t resourcesLen = ReadBe32Raw(lenBytes);
    constexpr uint32_t kMaximumThumbnailResourceBytes = 128u * 1024u * 1024u;
    if (resourcesLen > kMaximumThumbnailResourceBytes) {
        note = "image-resource section exceeds the 128 MiB thumbnail safety limit";
        return std::nullopt;
    }
    std::vector<uint8_t> d(resourcesLen);
    if (!ReadExact(f, d.data(), d.size())) {
        note = "truncated image-resource section";
        return std::nullopt;
    }

    size_t p = 0;
    const size_t end = d.size();
    while (p < end) {
        if (p > end || end - p < 7u || std::memcmp(d.data() + p, "8BIM", 4) != 0) {
            note = "unsupported image-resource signature";
            return std::nullopt;
        }
        p += 4;
        const uint16_t id = ReadBe16(d, p);
        p += 2;
        const uint8_t nameLen = d[p++];
        if (nameLen > end - p) { note = "truncated image-resource name"; return std::nullopt; }
        p += nameLen;
        if ((1u + static_cast<unsigned>(nameLen)) & 1u) {
            if (p >= end) { note = "truncated image-resource name padding"; return std::nullopt; }
            ++p;
        }
        if (p > end || end - p < 4u) { note = "truncated image-resource length"; return std::nullopt; }
        const uint32_t size = ReadBe32(d, p);
        p += 4;
        if (size > end - p) { note = "truncated image-resource payload"; return std::nullopt; }

        if (id == 1036 && size >= 28u) {
            const size_t payload = p;
            const uint32_t format = ReadBe32(d, payload);
            const uint32_t compressedSize = ReadBe32(d, payload + 20u);
            if (format != 1u) { note = "embedded Photoshop thumbnail is not JPEG"; return std::nullopt; }
            const size_t jpegStart = payload + 28u;
            const size_t payloadEnd = payload + static_cast<size_t>(size);
            size_t jpegSize = static_cast<size_t>(compressedSize);
            if (jpegSize == 0u || jpegSize > payloadEnd - jpegStart) jpegSize = payloadEnd - jpegStart;
            if (jpegSize < 4u) { note = "embedded JPEG thumbnail is empty"; return std::nullopt; }
            return std::vector<uint8_t>(d.begin() + static_cast<std::ptrdiff_t>(jpegStart),
                d.begin() + static_cast<std::ptrdiff_t>(jpegStart + jpegSize));
        }
        p += size;
        if (size & 1u) {
            if (p >= end) break;
            ++p;
        }
    }
    note = "PSD contains no Image Resource 1036 JPEG thumbnail";
    return std::nullopt;
}

DecodedReplacementImage DecodeRgbaMemory(const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) throw std::runtime_error("Image memory buffer is empty.");
    CoInit co;
    ComPtr<IWICImagingFactory> factory;
    CheckHr(CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory)), "Cannot create WIC imaging factory.");

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!hmem) throw std::runtime_error("Cannot allocate WIC thumbnail memory.");
    void* ptr = GlobalLock(hmem);
    if (!ptr) {
        GlobalFree(hmem);
        throw std::runtime_error("Cannot lock WIC thumbnail memory.");
    }
    std::memcpy(ptr, bytes.data(), bytes.size());
    GlobalUnlock(hmem);

    ComPtr<IStream> stream;
    HRESULT hr = CreateStreamOnHGlobal(hmem, TRUE, &stream);
    if (FAILED(hr)) {
        GlobalFree(hmem);
        CheckHr(hr, "Cannot create WIC thumbnail stream.");
    }

    ComPtr<IWICBitmapDecoder> decoder;
    CheckHr(factory->CreateDecoderFromStream(
        stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder),
        "Cannot decode embedded PSD JPEG thumbnail.");

    ComPtr<IWICBitmapFrameDecode> frame;
    CheckHr(decoder->GetFrame(0, &frame), "Cannot read embedded PSD thumbnail frame.");
    UINT w = 0, h = 0;
    CheckHr(frame->GetSize(&w, &h), "Cannot read embedded PSD thumbnail dimensions.");
    if (!w || !h) throw std::runtime_error("Embedded PSD thumbnail has zero size.");

    ComPtr<IWICFormatConverter> converter;
    CheckHr(factory->CreateFormatConverter(&converter), "Cannot create WIC thumbnail converter.");
    CheckHr(converter->Initialize(
        frame.Get(), GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom),
        "Cannot convert embedded PSD thumbnail to RGBA.");

    DecodedReplacementImage out;
    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<size_t>(w) * h * 4u);
    CheckHr(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(out.rgba.size()), out.rgba.data()),
            "Cannot read embedded PSD thumbnail pixels.");
    return out;
}

psdtext::RgbRaster RgbaToRgbScaled(
    const DecodedReplacementImage& source,
    uint32_t maxEdge) {
    double scale = 1.0;
    if (maxEdge > 0) {
        scale = std::min(
            1.0,
            static_cast<double>(maxEdge) /
                static_cast<double>(std::max(source.width, source.height)));
    }
    const uint32_t w = std::max<uint32_t>(
        1, static_cast<uint32_t>(std::lround(source.width * scale)));
    const uint32_t h = std::max<uint32_t>(
        1, static_cast<uint32_t>(std::lround(source.height * scale)));

    psdtext::RgbRaster out;
    out.width = w;
    out.height = h;
    out.rgb.resize(static_cast<size_t>(w) * h * 3u);
    for (uint32_t y = 0; y < h; ++y) {
        const double sy = ((static_cast<double>(y) + 0.5) * source.height / h) - 0.5;
        for (uint32_t x = 0; x < w; ++x) {
            const double sx = ((static_cast<double>(x) + 0.5) * source.width / w) - 0.5;
            const auto p = SampleBilinear(source.rgba, source.width, source.height, sx, sy);
            const double a = std::clamp(p.a, 0.0, 1.0);
            const size_t d = (static_cast<size_t>(y) * w + x) * 3u;
            // JPEG thumbnail is opaque, but composite over a neutral checker-safe
            // background in case a nonstandard codec returns alpha.
            const double bg = 0.18;
            out.rgb[d + 0] = static_cast<uint8_t>(std::clamp(
                std::lround((p.r + bg * (1.0 - a)) * 255.0), 0l, 255l));
            out.rgb[d + 1] = static_cast<uint8_t>(std::clamp(
                std::lround((p.g + bg * (1.0 - a)) * 255.0), 0l, 255l));
            out.rgb[d + 2] = static_cast<uint8_t>(std::clamp(
                std::lround((p.b + bg * (1.0 - a)) * 255.0), 0l, 255l));
        }
    }
    return out;
}

} // namespace

ImagePlacement ResolveImagePlacement(
    double sourceWidth,
    double sourceHeight,
    double targetWidth,
    double targetHeight,
    ImageFitMode mode,
    double userScale,
    double offsetX,
    double offsetY) {
    sourceWidth = std::max(1.0, sourceWidth);
    sourceHeight = std::max(1.0, sourceHeight);
    targetWidth = std::max(1.0, targetWidth);
    targetHeight = std::max(1.0, targetHeight);

    double drawW = targetWidth;
    double drawH = targetHeight;
    switch (mode) {
        case ImageFitMode::Contain: {
            const double scale = std::min(targetWidth / sourceWidth, targetHeight / sourceHeight);
            drawW = sourceWidth * scale;
            drawH = sourceHeight * scale;
            break;
        }
        case ImageFitMode::Cover: {
            const double scale = std::max(targetWidth / sourceWidth, targetHeight / sourceHeight);
            drawW = sourceWidth * scale;
            drawH = sourceHeight * scale;
            break;
        }
        case ImageFitMode::Stretch:
            drawW = targetWidth;
            drawH = targetHeight;
            break;
        case ImageFitMode::Center:
            // Center means native source pixels, no automatic fit/fill scaling.
            drawW = sourceWidth;
            drawH = sourceHeight;
            break;
    }

    const double scale = std::clamp(userScale, 0.05, 20.0);
    drawW = std::max(1e-6, drawW * scale);
    drawH = std::max(1e-6, drawH * scale);
    return ImagePlacement{
        drawW, drawH,
        (targetWidth - drawW) * 0.5 + offsetX,
        (targetHeight - drawH) * 0.5 + offsetY
    };
}

DecodedReplacementImage LoadReplacementImageWic(const std::filesystem::path& path) {
    DecodedReplacementImage out;
    out.rgba = DecodeRgba(path, out.width, out.height);
    return out;
}

std::optional<psdtext::RgbRaster> LoadPsdEmbeddedThumbnailWic(
    const std::filesystem::path& psdPath,
    uint32_t maxEdge,
    std::string& note) {
    try {
        auto jpeg = ExtractPhotoshopThumbnailJpeg(psdPath, note);
        if (!jpeg) return std::nullopt;
        auto rgba = DecodeRgbaMemory(*jpeg);
        auto rgb = RgbaToRgbScaled(rgba, maxEdge);
        note = "using PSD embedded JPEG thumbnail fallback";
        return rgb;
    } catch (const std::exception& e) {
        note = std::string("embedded-thumbnail fallback failed: ") + e.what();
        return std::nullopt;
    }
}

psdtext::ImageRaster TransformReplacementImage(
    const DecodedReplacementImage& source,
    uint32_t targetWidth,
    uint32_t targetHeight,
    const ImageTransform& transform,
    const std::atomic<uint64_t>* generation,
    uint64_t expectedGeneration) {
    if (source.width == 0 || source.height == 0 || source.rgba.empty()) {
        throw std::runtime_error("Replacement source image is empty.");
    }
    return ResizeToTarget(
        source.rgba, source.width, source.height,
        targetWidth, targetHeight, transform, generation, expectedGeneration);
}

std::vector<uint8_t> EncodePngRgbaWic(const psdtext::ImageRaster& raster) {
    if (raster.width == 0 || raster.height == 0 ||
        raster.rgba.size() != static_cast<std::size_t>(raster.width) * raster.height * 4u) {
        throw std::runtime_error("Invalid RGBA raster for PNG encoding.");
    }

    CoInit co;
    ComPtr<IWICImagingFactory> factory;
    CheckHr(CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory)), "Cannot create WIC imaging factory for Smart Object PNG.");

    ComPtr<IStream> stream;
    CheckHr(CreateStreamOnHGlobal(nullptr, TRUE, &stream),
            "Cannot create Smart Object PNG memory stream.");

    ComPtr<IWICBitmapEncoder> encoder;
    CheckHr(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder),
            "Cannot create WIC PNG encoder for Smart Object source.");
    CheckHr(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache),
            "Cannot initialize Smart Object PNG encoder.");

    ComPtr<IWICBitmapFrameEncode> frame;
    CheckHr(encoder->CreateNewFrame(&frame, nullptr),
            "Cannot create Smart Object PNG frame.");
    CheckHr(frame->Initialize(nullptr), "Cannot initialize Smart Object PNG frame.");
    CheckHr(frame->SetSize(raster.width, raster.height), "Cannot set Smart Object PNG size.");

    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    CheckHr(frame->SetPixelFormat(&format), "Cannot set Smart Object PNG pixel format.");
    if (format != GUID_WICPixelFormat32bppBGRA) {
        throw std::runtime_error("WIC PNG encoder rejected 32bpp BGRA.");
    }

    std::vector<uint8_t> bgra(raster.rgba.size());
    for (std::size_t i = 0; i < raster.rgba.size(); i += 4u) {
        bgra[i + 0u] = raster.rgba[i + 2u];
        bgra[i + 1u] = raster.rgba[i + 1u];
        bgra[i + 2u] = raster.rgba[i + 0u];
        bgra[i + 3u] = raster.rgba[i + 3u];
    }
    const UINT stride = raster.width * 4u;
    CheckHr(frame->WritePixels(
        raster.height, stride, static_cast<UINT>(bgra.size()), bgra.data()),
        "Cannot write Smart Object PNG pixels.");
    CheckHr(frame->Commit(), "Cannot commit Smart Object PNG frame.");
    CheckHr(encoder->Commit(), "Cannot commit Smart Object PNG encoder.");

    HGLOBAL hglobal = nullptr;
    CheckHr(GetHGlobalFromStream(stream.Get(), &hglobal),
            "Cannot access Smart Object PNG memory stream.");
    STATSTG stat{};
    CheckHr(stream->Stat(&stat, STATFLAG_NONAME),
            "Cannot query Smart Object PNG stream size.");
    if (stat.cbSize.QuadPart <= 0 ||
        static_cast<ULONGLONG>(stat.cbSize.QuadPart) > static_cast<ULONGLONG>(GlobalSize(hglobal))) {
        throw std::runtime_error("Encoded Smart Object PNG stream size is invalid.");
    }
    const SIZE_T size = static_cast<SIZE_T>(stat.cbSize.QuadPart);
    const void* ptr = GlobalLock(hglobal);
    if (!ptr || size == 0) {
        if (ptr) GlobalUnlock(hglobal);
        throw std::runtime_error("Encoded Smart Object PNG is empty.");
    }
    std::vector<uint8_t> out(
        static_cast<const uint8_t*>(ptr),
        static_cast<const uint8_t*>(ptr) + size);
    GlobalUnlock(hglobal);
    return out;
}

PreparedImageReplacement LoadAndFitImageWic(
    const std::filesystem::path& path,
    uint32_t targetWidth,
    uint32_t targetHeight,
    ImageFitMode mode) {
    auto source = LoadReplacementImageWic(path);
    ImageTransform transform;
    transform.fit_mode = mode;
    PreparedImageReplacement out;
    out.source_width = source.width;
    out.source_height = source.height;
    out.raster = TransformReplacementImage(source, targetWidth, targetHeight, transform);
    return out;
}
