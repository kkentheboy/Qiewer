#include <qiewer_preview/pbr/pbr_export.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <wincodec.h>
#endif

namespace qiewer::preview::pbr {
namespace {

void SetError(std::string* error, const char* text) {
    if (error) *error = text ? text : "unknown error";
}

const char* Extension(ExportFormat format) noexcept {
    switch (format) {
    case ExportFormat::Png: return "png";
    case ExportFormat::Jpeg: return "jpg";
    case ExportFormat::Tga: return "tga";
    }
    return "bin";
}

const char* Suffix(Map map) noexcept {
    switch (map) {
    case Map::Diffuse: return "Diffuse";
    case Map::Normal: return "Normal";
    case Map::Height: return "Height";
    case Map::Roughness: return "Roughness";
    case Map::Ao: return "AO";
    case Map::Metallic: return "Metallic";
    default: return "Unknown";
    }
}

std::string SafeName(std::string name) {
    if (name.empty()) name = "PBR_Texture";
    for (char& c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || u < 32u) c = '_';
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
    if (name.empty()) name = "PBR_Texture";
    return name;
}

bool ToRgba(const Result& result, Map map, Rgba8Image& rgba, Gray8Image& gray, bool& isGray) {
    rgba = {}; gray = {}; isGray = false;
    switch (map) {
    case Map::Diffuse: rgba = result.diffuse; return !rgba.Empty();
    case Map::Normal: rgba = result.normal; return !rgba.Empty();
    case Map::Height: gray = result.height; isGray = true; return !gray.Empty();
    case Map::Roughness: gray = result.roughness; isGray = true; return !gray.Empty();
    case Map::Ao: gray = result.ao; isGray = true; return !gray.Empty();
    case Map::Metallic: gray = result.metallic; isGray = true; return !gray.Empty();
    default: return false;
    }
}

std::vector<std::uint8_t> MaterializeGray(const Gray8Image& image) {
    if (!image.uniform) return image.pixels;
    return std::vector<std::uint8_t>(static_cast<std::size_t>(image.width) * image.height, image.uniformValue);
}

bool EncodeTgaRgba(const Rgba8Image& image, std::vector<std::uint8_t>& bytes) {
    if (image.Empty() || image.width > 65535u || image.height > 65535u) return false;
    const std::size_t payload = static_cast<std::size_t>(image.width) * image.height * 4u;
    bytes.assign(18u + payload, 0u);
    bytes[2] = 2u; // uncompressed true color
    bytes[12] = static_cast<std::uint8_t>(image.width & 0xffu);
    bytes[13] = static_cast<std::uint8_t>((image.width >> 8u) & 0xffu);
    bytes[14] = static_cast<std::uint8_t>(image.height & 0xffu);
    bytes[15] = static_cast<std::uint8_t>((image.height >> 8u) & 0xffu);
    bytes[16] = 32u;
    bytes[17] = 0x28u; // top-left origin + 8 alpha bits
    auto* d = bytes.data() + 18u;
    for (std::size_t i = 0; i < static_cast<std::size_t>(image.width) * image.height; ++i) {
        d[i * 4u] = image.pixels[i * 4u + 2u];
        d[i * 4u + 1u] = image.pixels[i * 4u + 1u];
        d[i * 4u + 2u] = image.pixels[i * 4u];
        d[i * 4u + 3u] = image.pixels[i * 4u + 3u];
    }
    return true;
}

bool EncodeTgaGray(const Gray8Image& image, std::vector<std::uint8_t>& bytes) {
    if (image.Empty() || image.width > 65535u || image.height > 65535u) return false;
    const auto pixels = MaterializeGray(image);
    bytes.assign(18u + pixels.size(), 0u);
    bytes[2] = 3u; // uncompressed grayscale
    bytes[12] = static_cast<std::uint8_t>(image.width & 0xffu);
    bytes[13] = static_cast<std::uint8_t>((image.width >> 8u) & 0xffu);
    bytes[14] = static_cast<std::uint8_t>(image.height & 0xffu);
    bytes[15] = static_cast<std::uint8_t>((image.height >> 8u) & 0xffu);
    bytes[16] = 8u;
    bytes[17] = 0x20u; // top-left origin
    std::copy(pixels.begin(), pixels.end(), bytes.begin() + 18u);
    return true;
}

#ifdef _WIN32
struct ComInit {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool own = SUCCEEDED(hr);
    ~ComInit() { if (own) CoUninitialize(); }
    bool Usable() const noexcept { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};

template <typename T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

bool CopyStreamBytes(IStream* stream, std::vector<std::uint8_t>& out) {
    HGLOBAL h = nullptr;
    if (FAILED(GetHGlobalFromStream(stream, &h)) || !h) return false;
    const SIZE_T size = GlobalSize(h);
    const void* p = GlobalLock(h);
    if (!p && size != 0u) return false;
    out.resize(static_cast<std::size_t>(size));
    if (size) std::memcpy(out.data(), p, static_cast<std::size_t>(size));
    if (p) GlobalUnlock(h);
    return true;
}

bool EncodeWicRaw(
    const std::uint8_t* pixels,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t stride,
    bool gray,
    ExportFormat format,
    int jpegQuality,
    std::vector<std::uint8_t>& out) {
    ComInit com;
    if (!com.Usable()) return false;
    IWICImagingFactory* factory = nullptr;
    IStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    bool ok = false;

    const GUID* container = format == ExportFormat::Png ? &GUID_ContainerFormatPng : &GUID_ContainerFormatJpeg;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if (FAILED(hr)) goto done;
    hr = CreateStreamOnHGlobal(nullptr, TRUE, &stream);
    if (FAILED(hr)) goto done;
    hr = factory->CreateEncoder(*container, nullptr, &encoder);
    if (FAILED(hr)) goto done;
    hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (FAILED(hr)) goto done;
    hr = encoder->CreateNewFrame(&frame, &props);
    if (FAILED(hr)) goto done;
    if (format == ExportFormat::Jpeg && props) {
        PROPBAG2 option{};
        option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        value.vt = VT_R4;
        value.fltVal = std::max(1, std::min(100, jpegQuality)) / 100.0f;
        props->Write(1u, &option, &value);
    }
    hr = frame->Initialize(props);
    if (FAILED(hr)) goto done;
    hr = frame->SetSize(width, height);
    if (FAILED(hr)) goto done;

    if (gray) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat8bppGray;
        hr = frame->SetPixelFormat(&pf);
        if (FAILED(hr) || !IsEqualGUID(pf, GUID_WICPixelFormat8bppGray)) goto done;
        hr = frame->WritePixels(height, stride, stride * height, const_cast<BYTE*>(pixels));
    } else if (format == ExportFormat::Jpeg) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
        hr = frame->SetPixelFormat(&pf);
        if (FAILED(hr) || !IsEqualGUID(pf, GUID_WICPixelFormat24bppBGR)) goto done;
        hr = frame->WritePixels(height, stride, stride * height, const_cast<BYTE*>(pixels));
    } else {
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
        hr = frame->SetPixelFormat(&pf);
        if (FAILED(hr) || !IsEqualGUID(pf, GUID_WICPixelFormat32bppBGRA)) goto done;
        hr = frame->WritePixels(height, stride, stride * height, const_cast<BYTE*>(pixels));
    }
    if (FAILED(hr)) goto done;
    if (FAILED(frame->Commit()) || FAILED(encoder->Commit())) goto done;
    ok = CopyStreamBytes(stream, out);

done:
    Release(props); Release(frame); Release(encoder); Release(stream); Release(factory);
    return ok;
}

bool EncodeWicRgba(const Rgba8Image& image, ExportFormat format, int jpegQuality, std::vector<std::uint8_t>& out) {
    if (image.Empty()) return false;
    if (format == ExportFormat::Jpeg) {
        std::vector<std::uint8_t> bgr(static_cast<std::size_t>(image.width) * image.height * 3u);
        for (std::size_t i = 0; i < static_cast<std::size_t>(image.width) * image.height; ++i) {
            bgr[i * 3u] = image.pixels[i * 4u + 2u];
            bgr[i * 3u + 1u] = image.pixels[i * 4u + 1u];
            bgr[i * 3u + 2u] = image.pixels[i * 4u];
        }
        return EncodeWicRaw(bgr.data(), image.width, image.height, image.width * 3u, false, format, jpegQuality, out);
    }
    std::vector<std::uint8_t> bgra(image.pixels.size());
    for (std::size_t i = 0; i < static_cast<std::size_t>(image.width) * image.height; ++i) {
        bgra[i * 4u] = image.pixels[i * 4u + 2u];
        bgra[i * 4u + 1u] = image.pixels[i * 4u + 1u];
        bgra[i * 4u + 2u] = image.pixels[i * 4u];
        bgra[i * 4u + 3u] = image.pixels[i * 4u + 3u];
    }
    return EncodeWicRaw(bgra.data(), image.width, image.height, image.width * 4u, false, format, jpegQuality, out);
}

bool EncodeWicGray(const Gray8Image& image, ExportFormat format, int jpegQuality, std::vector<std::uint8_t>& out) {
    if (image.Empty()) return false;
    const auto pixels = MaterializeGray(image);
    return EncodeWicRaw(pixels.data(), image.width, image.height, image.width, true, format, jpegQuality, out);
}
#endif

std::array<std::uint32_t, 256> MakeCrcTable() {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256u; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xedb88320u ^ (c >> 1u)) : (c >> 1u);
        t[i] = c;
    }
    return t;
}

std::uint32_t Crc32(const std::vector<std::uint8_t>& data) {
    static const auto table = MakeCrcTable();
    std::uint32_t c = 0xffffffffu;
    for (auto b : data) c = table[(c ^ b) & 0xffu] ^ (c >> 8u);
    return c ^ 0xffffffffu;
}

void U16(std::vector<std::uint8_t>& v, std::uint16_t x) {
    v.push_back(static_cast<std::uint8_t>(x)); v.push_back(static_cast<std::uint8_t>(x >> 8u));
}
void U32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    U16(v, static_cast<std::uint16_t>(x)); U16(v, static_cast<std::uint16_t>(x >> 16u));
}

struct CentralEntry {
    std::string path;
    std::uint32_t crc = 0u;
    std::uint32_t size = 0u;
    std::uint32_t localOffset = 0u;
};

} // namespace

bool EncodeSingle(
    Map map,
    const Result& result,
    ExportFormat format,
    int jpegQuality,
    EncodedFile& out,
    std::string* error) {
#ifndef _WIN32
    (void)jpegQuality;
#endif
    Rgba8Image rgba;
    Gray8Image gray;
    bool isGray = false;
    if (!ToRgba(result, map, rgba, gray, isGray)) {
        SetError(error, "requested map was not generated");
        return false;
    }
    bool ok = false;
    if (format == ExportFormat::Tga) {
        ok = isGray ? EncodeTgaGray(gray, out.bytes) : EncodeTgaRgba(rgba, out.bytes);
    } else {
#ifdef _WIN32
        ok = isGray ? EncodeWicGray(gray, format, jpegQuality, out.bytes)
                    : EncodeWicRgba(rgba, format, jpegQuality, out.bytes);
#else
        SetError(error, "PNG/JPEG export requires Windows WIC; TGA is portable");
        return false;
#endif
    }
    if (!ok) {
        SetError(error, "image encoder failed");
        return false;
    }
    out.filename = std::string(Suffix(map)) + "." + Extension(format);
    return true;
}

bool EncodeMapSet(
    const Result& result,
    const ExportOptions& options,
    std::vector<EncodedFile>& out,
    std::string* error) {
    out.clear();
    const std::string project = SafeName(options.projectName);
    const Map order[] = {Map::Diffuse, Map::Normal, Map::Height, Map::Roughness, Map::Ao, Map::Metallic};
    for (Map map : order) {
        if (!Any(options.include & map)) continue;
        if (map == Map::Metallic && result.metallic.uniform && !options.includeUniformMetallic) continue;
        EncodedFile f;
        if (!EncodeSingle(map, result, options.format, options.jpegQuality, f, error)) return false;
        f.filename = project + "_" + Suffix(map) + "." + Extension(options.format);
        out.push_back(std::move(f));
    }
    return true;
}

bool BuildZipBundle(
    const std::vector<EncodedFile>& files,
    const std::string& folderName,
    std::vector<std::uint8_t>& zipBytes,
    std::string* error) {
    if (files.size() > 65535u) { SetError(error, "ZIP32 file-count limit exceeded"); return false; }
    zipBytes.clear();
    const std::string folder = SafeName(folderName);
    std::vector<CentralEntry> central;
    central.reserve(files.size());

    for (const auto& f : files) {
        if (f.bytes.size() > std::numeric_limits<std::uint32_t>::max() || zipBytes.size() > std::numeric_limits<std::uint32_t>::max()) {
            SetError(error, "ZIP32 4GiB limit exceeded"); return false;
        }
        CentralEntry e;
        e.path = folder + "/" + SafeName(f.filename);
        if (e.path.size() > 65535u) { SetError(error, "ZIP path too long"); return false; }
        e.crc = Crc32(f.bytes);
        e.size = static_cast<std::uint32_t>(f.bytes.size());
        e.localOffset = static_cast<std::uint32_t>(zipBytes.size());

        U32(zipBytes, 0x04034b50u); U16(zipBytes, 20u); U16(zipBytes, 0x0800u); U16(zipBytes, 0u);
        U16(zipBytes, 0u); U16(zipBytes, 0u); U32(zipBytes, e.crc); U32(zipBytes, e.size); U32(zipBytes, e.size);
        U16(zipBytes, static_cast<std::uint16_t>(e.path.size())); U16(zipBytes, 0u);
        zipBytes.insert(zipBytes.end(), e.path.begin(), e.path.end());
        zipBytes.insert(zipBytes.end(), f.bytes.begin(), f.bytes.end());
        central.push_back(std::move(e));
    }

    if (zipBytes.size() > std::numeric_limits<std::uint32_t>::max()) { SetError(error, "ZIP32 4GiB limit exceeded"); return false; }
    const std::uint32_t centralOffset = static_cast<std::uint32_t>(zipBytes.size());
    for (const auto& e : central) {
        U32(zipBytes, 0x02014b50u); U16(zipBytes, 20u); U16(zipBytes, 20u); U16(zipBytes, 0x0800u); U16(zipBytes, 0u);
        U16(zipBytes, 0u); U16(zipBytes, 0u); U32(zipBytes, e.crc); U32(zipBytes, e.size); U32(zipBytes, e.size);
        U16(zipBytes, static_cast<std::uint16_t>(e.path.size())); U16(zipBytes, 0u); U16(zipBytes, 0u); U16(zipBytes, 0u);
        U16(zipBytes, 0u); U32(zipBytes, 0u); U32(zipBytes, e.localOffset);
        zipBytes.insert(zipBytes.end(), e.path.begin(), e.path.end());
    }
    const std::uint32_t centralSize = static_cast<std::uint32_t>(zipBytes.size() - centralOffset);
    U32(zipBytes, 0x06054b50u); U16(zipBytes, 0u); U16(zipBytes, 0u);
    U16(zipBytes, static_cast<std::uint16_t>(central.size())); U16(zipBytes, static_cast<std::uint16_t>(central.size()));
    U32(zipBytes, centralSize); U32(zipBytes, centralOffset); U16(zipBytes, 0u);
    return true;
}

} // namespace qiewer::preview::pbr
