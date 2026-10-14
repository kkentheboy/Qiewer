#include <windows.h>
#include "../../src/thumbnail_provider_versions.h"
#include "../../src/thumbnail_badge.h"
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include "../../src/jpeg_fast_decoder.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define TINYEXR_USE_MINIZ 1
#define TINYEXR_USE_THREAD 0
#define TINYEXR_USE_OPENMP 0
#define TINYEXR_IMPLEMENTATION
#include "tinyexr.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <iterator>
#include <string_view>
#include <new>
#include <string>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace {

extern "C" IMAGE_DOS_HEADER __ImageBase;

constexpr CLSID kClsid = {
    0x754a66fe, 0xd13e, 0x445b, {0xba, 0x7e, 0x57, 0x90, 0x86, 0xff, 0x28, 0x2b}};
constexpr wchar_t kClassKey[] =
    L"Software\\Classes\\CLSID\\{754A66FE-D13E-445B-BA7E-579086FF282B}";
constexpr const wchar_t* kVersion = fasticc::thumbnail_versions::kRasterProvider;
constexpr std::uint64_t kMaximumRasterBytes = 256ull * 1024ull * 1024ull;
// Common 8K lat-long environments are 8192x4096 (32 MP). Keep them supported
// while still rejecting unusually large inputs before TinyEXR allocation.
constexpr std::uint64_t kMaximumExrPixels = 40ull * 1024ull * 1024ull;
constexpr UINT kMaximumThumbnailEdge = 2048u;

std::atomic<ULONG> gObjectCount{0u};
std::atomic<ULONG> gServerLocks{0u};

template <typename T>
void SafeRelease(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

bool CheckedBgraBytes(UINT width, UINT height, std::size_t& bytes) noexcept {
    bytes = 0u;
    if (width == 0u || height == 0u) return false;
    const std::uint64_t count = static_cast<std::uint64_t>(width) * height * 4ull;
    if (count > std::numeric_limits<std::size_t>::max() || count > UINT_MAX) return false;
    bytes = static_cast<std::size_t>(count);
    return true;
}

HRESULT GetStreamSize(IStream* stream, std::uint64_t& size) noexcept {
    size = 0u;
    if (!stream) return E_INVALIDARG;
    STATSTG stat{};
    const HRESULT hr = stream->Stat(&stat, STATFLAG_NONAME);
    if (FAILED(hr)) return hr;
    size = stat.cbSize.QuadPart;
    return S_OK;
}

HRESULT ReadStreamAt(IStream* stream, std::uint64_t offset, void* output, ULONG bytes) noexcept {
    if (!stream || (!output && bytes != 0u)) return E_INVALIDARG;
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max())) {
        return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    }
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    HRESULT hr = stream->Seek(position, STREAM_SEEK_SET, nullptr);
    if (FAILED(hr)) return hr;
    BYTE* target = static_cast<BYTE*>(output);
    ULONG total = 0u;
    while (total < bytes) {
        ULONG received = 0u;
        hr = stream->Read(target + total, bytes - total, &received);
        if (FAILED(hr)) return hr;
        if (received == 0u) return STG_E_READFAULT;
        total += received;
    }
    return S_OK;
}

HRESULT ReadStreamPrefix(IStream* stream, std::size_t maximumBytes, std::vector<BYTE>& bytes) noexcept {
    bytes.clear();
    std::uint64_t size = 0u;
    HRESULT hr = GetStreamSize(stream, size);
    if (FAILED(hr)) return hr;
    const std::size_t count = static_cast<std::size_t>(std::min<std::uint64_t>(size, maximumBytes));
    if (count == 0u) return STG_E_READFAULT;
    try { bytes.resize(count); } catch (...) { return E_OUTOFMEMORY; }
    hr = ReadStreamAt(stream, 0u, bytes.data(), static_cast<ULONG>(count));
    if (FAILED(hr)) bytes.clear();
    return hr;
}

HRESULT RewindStream(IStream* stream) noexcept {
    if (!stream) return E_INVALIDARG;
    LARGE_INTEGER start{};
    return stream->Seek(start, STREAM_SEEK_SET, nullptr);
}

HRESULT ReadWholeStream(IStream* stream, std::vector<BYTE>& bytes) noexcept {
    bytes.clear();
    if (!stream) return E_INVALIDARG;
    STATSTG stat{};
    HRESULT hr = stream->Stat(&stat, STATFLAG_NONAME);
    if (FAILED(hr)) return hr;
    const std::uint64_t size = stat.cbSize.QuadPart;
    if (size < 4u || size > kMaximumRasterBytes || size > SIZE_MAX) {
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    try {
        bytes.resize(static_cast<std::size_t>(size));
    } catch (...) {
        return E_OUTOFMEMORY;
    }
    LARGE_INTEGER start{};
    hr = stream->Seek(start, STREAM_SEEK_SET, nullptr);
    if (FAILED(hr)) {
        bytes.clear();
        return hr;
    }
    std::size_t offset = 0u;
    while (offset < bytes.size()) {
        const ULONG request = static_cast<ULONG>(std::min<std::size_t>(
            bytes.size() - offset, static_cast<std::size_t>(4u * 1024u * 1024u)));
        ULONG received = 0u;
        hr = stream->Read(bytes.data() + offset, request, &received);
        if (FAILED(hr) || received == 0u) {
            bytes.clear();
            return FAILED(hr) ? hr : STG_E_READFAULT;
        }
        offset += received;
    }
    return S_OK;
}

HRESULT CreateSrgbContext(IWICImagingFactory* factory, IWICColorContext** output) noexcept {
    if (!factory || !output) return E_INVALIDARG;
    *output = nullptr;
    IWICColorContext* context = nullptr;
    HRESULT hr = factory->CreateColorContext(&context);
    if (SUCCEEDED(hr)) hr = context->InitializeFromExifColorSpace(1u);
    if (SUCCEEDED(hr)) {
        *output = context;
        context = nullptr;
    }
    SafeRelease(context);
    return hr;
}


bool ValidateIccProfileBytes(const std::vector<BYTE>& bytes) noexcept {
    if (bytes.size() < 128u || bytes.size() > 64u * 1024u * 1024u) return false;
    const auto be32 = [](const BYTE* p) noexcept -> std::uint32_t {
        return (static_cast<std::uint32_t>(p[0]) << 24u) |
            (static_cast<std::uint32_t>(p[1]) << 16u) |
            (static_cast<std::uint32_t>(p[2]) << 8u) |
            static_cast<std::uint32_t>(p[3]);
    };
    const std::uint32_t declared = be32(bytes.data());
    if (declared < 128u || declared > bytes.size()) return false;
    if (bytes[36] != 'a' || bytes[37] != 'c' || bytes[38] != 's' || bytes[39] != 'p') return false;
    const bool xyz = bytes[20] == 'X' && bytes[21] == 'Y' && bytes[22] == 'Z' && bytes[23] == ' ';
    const bool lab = bytes[20] == 'L' && bytes[21] == 'a' && bytes[22] == 'b' && bytes[23] == ' ';
    return xyz || lab;
}

bool IccProfileHasColorSpace(const std::vector<BYTE>& bytes,
                             char c0, char c1, char c2, char c3) noexcept {
    return ValidateIccProfileBytes(bytes) && bytes.size() >= 20u &&
        bytes[16] == static_cast<BYTE>(c0) && bytes[17] == static_cast<BYTE>(c1) &&
        bytes[18] == static_cast<BYTE>(c2) && bytes[19] == static_cast<BYTE>(c3);
}

bool IccProfileIsRgb(const std::vector<BYTE>& bytes) noexcept {
    return IccProfileHasColorSpace(bytes, 'R', 'G', 'B', ' ');
}

bool IccProfileIsCmyk(const std::vector<BYTE>& bytes) noexcept {
    return IccProfileHasColorSpace(bytes, 'C', 'M', 'Y', 'K');
}

bool ReadProfileFile(const std::wstring& path, std::vector<BYTE>& bytes) noexcept {
    bytes.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) != FALSE && size.QuadPart >= 128 &&
        size.QuadPart <= 64ll * 1024ll * 1024ll && size.QuadPart <= UINT_MAX;
    if (ok) {
        try { bytes.resize(static_cast<std::size_t>(size.QuadPart)); }
        catch (...) { ok = false; }
    }
    DWORD total = 0u;
    while (ok && total < bytes.size()) {
        DWORD read = 0u;
        const DWORD request = static_cast<DWORD>(std::min<std::size_t>(
            bytes.size() - total, 4u * 1024u * 1024u));
        if (!ReadFile(file, bytes.data() + total, request, &read, nullptr) || read == 0u) {
            ok = false;
            break;
        }
        total += read;
    }
    CloseHandle(file);
    if (!ok || total != bytes.size() || !ValidateIccProfileBytes(bytes)) bytes.clear();
    return !bytes.empty();
}

const std::vector<BYTE>& SafeDefaultCmykProfile() noexcept {
    static const std::vector<BYTE> profile = []() {
        std::vector<std::wstring> candidates;
        const wchar_t* commonRoots[] = {L"CommonProgramFiles", L"CommonProgramFiles(x86)"};
        for (const wchar_t* variable : commonRoots) {
            wchar_t commonFiles[MAX_PATH]{};
            const DWORD commonLength = GetEnvironmentVariableW(
                variable, commonFiles, ARRAYSIZE(commonFiles));
            if (commonLength > 0u && commonLength < ARRAYSIZE(commonFiles)) {
                candidates.emplace_back(std::wstring(commonFiles) +
                    L"\\Adobe\\Color\\Profiles\\Recommended\\USWebCoatedSWOP.icc");
            }
        }
        wchar_t windowsDir[MAX_PATH]{};
        const UINT windowsLength = GetWindowsDirectoryW(windowsDir, ARRAYSIZE(windowsDir));
        if (windowsLength > 0u && windowsLength < ARRAYSIZE(windowsDir)) {
            const std::wstring colorDir = std::wstring(windowsDir) +
                L"\\System32\\spool\\drivers\\color\\";
            candidates.emplace_back(colorDir + L"USWebCoatedSWOP.icc");
            candidates.emplace_back(colorDir + L"RSWOP.icm");
        }
        for (const std::wstring& candidate : candidates) {
            std::vector<BYTE> found;
            if (ReadProfileFile(candidate, found) && IccProfileIsCmyk(found)) return found;
        }
        return std::vector<BYTE>{};
    }();
    return profile;
}

HRESULT GetPreferredFrameColorContext(IWICImagingFactory* factory,
                                      IWICBitmapFrameDecode* frame,
                                      IWICColorContext** output) noexcept {
    if (!factory || !frame || !output) return E_INVALIDARG;
    *output = nullptr;
    UINT count = 0u;
    HRESULT hr = frame->GetColorContexts(0u, nullptr, &count);
    if (FAILED(hr) || count == 0u || count > 64u) return S_FALSE;
    std::vector<IWICColorContext*> contexts(count, nullptr);
    for (UINT i = 0u; i < count; ++i) {
        hr = factory->CreateColorContext(&contexts[i]);
        if (FAILED(hr)) {
            for (auto*& context : contexts) SafeRelease(context);
            return hr;
        }
    }
    UINT actual = 0u;
    hr = frame->GetColorContexts(count, contexts.data(), &actual);
    if (SUCCEEDED(hr)) {
        IWICColorContext* fallback = nullptr;
        const UINT boundedActual = std::min(actual, count);
        for (UINT i = 0u; i < boundedActual; ++i) {
            WICColorContextType type = WICColorContextUninitialized;
            if (FAILED(contexts[i]->GetType(&type))) continue;
            if (type == WICColorContextProfile) {
                *output = contexts[i];
                (*output)->AddRef();
                break;
            }
            if (!fallback && type == WICColorContextExifColorSpace) fallback = contexts[i];
        }
        if (!*output && fallback) {
            *output = fallback;
            (*output)->AddRef();
        }
    }
    for (auto*& context : contexts) SafeRelease(context);
    return *output ? S_OK : S_FALSE;
}

HRESULT GetColorContextProfile(IWICColorContext* context, std::vector<BYTE>& profile) noexcept {
    profile.clear();
    if (!context) return E_INVALIDARG;
    WICColorContextType type = WICColorContextUninitialized;
    HRESULT hr = context->GetType(&type);
    if (FAILED(hr) || type != WICColorContextProfile) return S_FALSE;
    UINT bytes = 0u;
    hr = context->GetProfileBytes(0u, nullptr, &bytes);
    if (FAILED(hr) || bytes == 0u) return FAILED(hr) ? hr : S_FALSE;
    try { profile.resize(bytes); } catch (...) { return E_OUTOFMEMORY; }
    UINT actual = 0u;
    hr = context->GetProfileBytes(bytes, profile.data(), &actual);
    if (FAILED(hr) || actual == 0u || actual > bytes) {
        profile.clear();
        return FAILED(hr) ? hr : E_FAIL;
    }
    profile.resize(actual);
    return S_OK;
}

HRESULT CopyPixels(IWICBitmapSource* source, UINT width, UINT height,
                   std::vector<BYTE>& output) noexcept {
    output.clear();
    if (!source || width == 0u || height == 0u) return E_INVALIDARG;
    std::size_t bytes = 0u;
    if (!CheckedBgraBytes(width, height, bytes)) return E_OUTOFMEMORY;
    try {
        output.resize(bytes);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
    const HRESULT hr = source->CopyPixels(
        nullptr, width * 4u, static_cast<UINT>(bytes), output.data());
    if (FAILED(hr)) output.clear();
    return hr;
}

HRESULT SampleCmykPixels(IWICBitmapSource* source, UINT sourceWidth, UINT sourceHeight,
                         UINT outputWidth, UINT outputHeight,
                         std::vector<BYTE>& output) noexcept {
    output.clear();
    std::size_t outputBytes = 0u;
    if (!source || sourceWidth == 0u || sourceHeight == 0u ||
        !CheckedBgraBytes(outputWidth, outputHeight, outputBytes)) return E_INVALIDARG;
    std::vector<BYTE> row;
    try {
        output.assign(outputBytes, 0u);
        row.assign(static_cast<std::size_t>(sourceWidth) * 4u, 0u);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
    for (UINT y = 0u; y < outputHeight; ++y) {
        const UINT sourceY = std::min(sourceHeight - 1u, static_cast<UINT>(
            ((static_cast<std::uint64_t>(y) * 2u + 1u) * sourceHeight) /
            (static_cast<std::uint64_t>(outputHeight) * 2u)));
        const WICRect rect{0, static_cast<INT>(sourceY), static_cast<INT>(sourceWidth), 1};
        const HRESULT hr = source->CopyPixels(&rect, sourceWidth * 4u,
            static_cast<UINT>(row.size()), row.data());
        if (FAILED(hr)) {
            output.clear();
            return hr;
        }
        for (UINT x = 0u; x < outputWidth; ++x) {
            const UINT sourceX = std::min(sourceWidth - 1u, static_cast<UINT>(
                ((static_cast<std::uint64_t>(x) * 2u + 1u) * sourceWidth) /
                (static_cast<std::uint64_t>(outputWidth) * 2u)));
            std::memcpy(output.data() + (static_cast<std::size_t>(y) * outputWidth + x) * 4u,
                row.data() + static_cast<std::size_t>(sourceX) * 4u, 4u);
        }
    }
    return S_OK;
}

HRESULT ConvertIccBgraToSrgb(IWICImagingFactory* factory, UINT width, UINT height,
                             const std::vector<BYTE>& sourcePixels,
                             const std::vector<BYTE>& icc,
                             std::vector<BYTE>& output) noexcept {
    output.clear();
    if (!factory || width == 0u || height == 0u || sourcePixels.empty() ||
        icc.empty() || icc.size() > UINT_MAX || !IccProfileIsRgb(icc)) return E_INVALIDARG;
    std::size_t expected = 0u;
    if (!CheckedBgraBytes(width, height, expected) || sourcePixels.size() < expected) {
        return E_INVALIDARG;
    }
    IWICColorContext* sourceContext = nullptr;
    IWICColorContext* srgbContext = nullptr;
    IWICBitmap* bitmap = nullptr;
    IWICColorTransform* transform = nullptr;
    HRESULT hr = factory->CreateColorContext(&sourceContext);
    if (SUCCEEDED(hr)) hr = sourceContext->InitializeFromMemory(
        const_cast<BYTE*>(icc.data()), static_cast<UINT>(icc.size()));
    if (SUCCEEDED(hr)) hr = CreateSrgbContext(factory, &srgbContext);
    if (SUCCEEDED(hr)) hr = factory->CreateBitmapFromMemory(
        width, height, GUID_WICPixelFormat32bppBGRA, width * 4u,
        static_cast<UINT>(expected), const_cast<BYTE*>(sourcePixels.data()), &bitmap);
    if (SUCCEEDED(hr)) hr = factory->CreateColorTransformer(&transform);
    if (SUCCEEDED(hr)) hr = transform->Initialize(
        bitmap, sourceContext, srgbContext, GUID_WICPixelFormat32bppPBGRA);
    if (SUCCEEDED(hr)) hr = CopyPixels(transform, width, height, output);
    SafeRelease(transform);
    SafeRelease(bitmap);
    SafeRelease(srgbContext);
    SafeRelease(sourceContext);
    return hr;
}

HRESULT ConvertIccCmykToSrgb(IWICImagingFactory* factory, UINT width, UINT height,
                             const std::vector<BYTE>& cmyk,
                             const std::vector<BYTE>& icc,
                             std::vector<BYTE>& output) noexcept {
    output.clear();
    if (!factory || width == 0u || height == 0u || cmyk.empty() ||
        icc.empty() || icc.size() > UINT_MAX || !IccProfileIsCmyk(icc)) return E_INVALIDARG;
    std::size_t expected = 0u;
    if (!CheckedBgraBytes(width, height, expected) || cmyk.size() < expected) {
        return E_INVALIDARG;
    }
    IWICColorContext* sourceContext = nullptr;
    IWICColorContext* srgbContext = nullptr;
    IWICBitmap* bitmap = nullptr;
    IWICColorTransform* transform = nullptr;
    HRESULT hr = factory->CreateColorContext(&sourceContext);
    if (SUCCEEDED(hr)) hr = sourceContext->InitializeFromMemory(
        const_cast<BYTE*>(icc.data()), static_cast<UINT>(icc.size()));
    if (SUCCEEDED(hr)) hr = CreateSrgbContext(factory, &srgbContext);
    if (SUCCEEDED(hr)) hr = factory->CreateBitmapFromMemory(
        width, height, GUID_WICPixelFormat32bppCMYK, width * 4u,
        static_cast<UINT>(expected), const_cast<BYTE*>(cmyk.data()), &bitmap);
    if (SUCCEEDED(hr)) hr = factory->CreateColorTransformer(&transform);
    if (SUCCEEDED(hr)) hr = transform->Initialize(
        bitmap, sourceContext, srgbContext, GUID_WICPixelFormat32bppPBGRA);
    if (SUCCEEDED(hr)) hr = CopyPixels(transform, width, height, output);
    SafeRelease(transform);
    SafeRelease(bitmap);
    SafeRelease(srgbContext);
    SafeRelease(sourceContext);
    return hr;
}

HRESULT ConvertCmykFallback(UINT width, UINT height, const std::vector<BYTE>& cmyk,
                            std::vector<BYTE>& output) noexcept {
    output.clear();
    std::size_t bytes = 0u;
    if (!CheckedBgraBytes(width, height, bytes) || cmyk.size() < bytes) return E_INVALIDARG;
    try {
        output.resize(bytes);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
    const std::size_t pixels = bytes / 4u;
    for (std::size_t i = 0u; i < pixels; ++i) {
        const BYTE* source = cmyk.data() + i * 4u;
        BYTE* target = output.data() + i * 4u;
        const UINT inverseK = 255u - source[3];
        const UINT r = ((255u - source[0]) * inverseK + 127u) / 255u;
        const UINT g = ((255u - source[1]) * inverseK + 127u) / 255u;
        const UINT b = ((255u - source[2]) * inverseK + 127u) / 255u;
        target[0] = static_cast<BYTE>(b);
        target[1] = static_cast<BYTE>(g);
        target[2] = static_cast<BYTE>(r);
        target[3] = 255u;
    }
    return S_OK;
}

void ComputeOutputSize(UINT width, UINT height, UINT requestedEdge,
                       UINT& outputWidth, UINT& outputHeight) noexcept {
    outputWidth = outputHeight = 0u;
    if (width == 0u || height == 0u) return;
    const UINT edge = std::clamp(requestedEdge, 1u, kMaximumThumbnailEdge);
    const UINT sourceEdge = std::max(width, height);
    if (sourceEdge <= edge) {
        outputWidth = width;
        outputHeight = height;
        return;
    }
    const double scale = static_cast<double>(edge) / static_cast<double>(sourceEdge);
    outputWidth = std::max(1u, static_cast<UINT>(width * scale + 0.5));
    outputHeight = std::max(1u, static_cast<UINT>(height * scale + 0.5));
}

HRESULT ResizeBgra(IWICImagingFactory* factory, UINT sourceWidth, UINT sourceHeight,
                   const std::vector<BYTE>& source, UINT requestedEdge,
                   UINT& outputWidth, UINT& outputHeight,
                   std::vector<BYTE>& output) noexcept {
    output.clear();
    ComputeOutputSize(sourceWidth, sourceHeight, requestedEdge, outputWidth, outputHeight);
    if (outputWidth == 0u || outputHeight == 0u) return E_INVALIDARG;
    if (outputWidth == sourceWidth && outputHeight == sourceHeight) {
        try {
            output = source;
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }
    std::size_t sourceBytes = 0u;
    if (!CheckedBgraBytes(sourceWidth, sourceHeight, sourceBytes) || source.size() < sourceBytes) {
        return E_INVALIDARG;
    }
    IWICBitmap* bitmap = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    HRESULT hr = factory->CreateBitmapFromMemory(
        sourceWidth, sourceHeight, GUID_WICPixelFormat32bppPBGRA,
        sourceWidth * 4u, static_cast<UINT>(sourceBytes),
        const_cast<BYTE*>(source.data()), &bitmap);
    if (SUCCEEDED(hr)) hr = factory->CreateBitmapScaler(&scaler);
    if (SUCCEEDED(hr)) hr = scaler->Initialize(
        bitmap, outputWidth, outputHeight, WICBitmapInterpolationModeFant);
    if (SUCCEEDED(hr)) hr = CopyPixels(scaler, outputWidth, outputHeight, output);
    SafeRelease(scaler);
    SafeRelease(bitmap);
    return hr;
}

HRESULT CreateBitmap(const std::vector<BYTE>& pixels, UINT width, UINT height,
                     HBITMAP* output) noexcept {
    if (!output) return E_POINTER;
    *output = nullptr;
    std::size_t expected = 0u;
    if (!CheckedBgraBytes(width, height, expected) || pixels.size() < expected) {
        return E_INVALIDARG;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1u;
    info.bmiHeader.biBitCount = 32u;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0u);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return HRESULT_FROM_WIN32(GetLastError());
    }
    std::memcpy(bits, pixels.data(), expected);
    *output = bitmap;
    return S_OK;
}

enum class RasterKind {
    Unknown,
    Gif,
    Jpeg,
    Tiff,
    Exr,
    RadianceHdr,
    Tga,
    Pxr,
    Iff,
    Eps,
    Svg,
    Png,
    Bmp,
    Heic,
    Avif,
    Jxr,
    Webp,
    Ico,
    Cr2,
    Cr3,
    Raf,
    Orf,
    Rw2,
    Nef,
    Arw,
    Dng,
    Pef,
    ThreeFr,
    Iiq,
    Rwl,
};

std::wstring RasterStreamExtensionLabel(IStream* stream) noexcept {
    if (!stream) return {};
    STATSTG stat{};
    if (FAILED(stream->Stat(&stat, STATFLAG_DEFAULT)) || !stat.pwcsName) return {};
    const wchar_t* extension = PathFindExtensionW(stat.pwcsName);
    std::wstring label;
    if (extension && *extension) {
        if (*extension == L'.') ++extension;
        label = extension;
        if (!label.empty()) CharUpperBuffW(label.data(), static_cast<DWORD>(label.size()));
    }
    CoTaskMemFree(stat.pwcsName);
    return label;
}

bool IsRawBadgeExtensionLabel(const std::wstring& label) noexcept {
    static constexpr std::array<const wchar_t*, 30> labels = {
        L"3FR", L"ARI", L"ARW", L"BAY", L"CR2", L"CR3", L"CRW", L"DCR", L"DNG",
        L"ERF", L"FFF", L"GPR", L"IIQ", L"K25", L"KDC", L"MEF", L"MOS", L"MRW",
        L"NEF", L"NRW", L"ORF", L"PEF", L"RAF", L"RAW", L"RW2", L"RWL", L"SR2",
        L"SRF", L"SRW", L"X3F"};
    for (const wchar_t* item : labels) {
        if (_wcsicmp(label.c_str(), item) == 0) return true;
    }
    return false;
}

std::wstring RequestedRasterBadgeLabel(const std::wstring& extensionLabel,
    RasterKind kind) noexcept {
    if (IsRawBadgeExtensionLabel(extensionLabel)) return extensionLabel;
    if (_wcsicmp(extensionLabel.c_str(), L"WEBP") == 0) return L"WEBP";
    if (_wcsicmp(extensionLabel.c_str(), L"ICO") == 0) return L"ICO";
    if (_wcsicmp(extensionLabel.c_str(), L"PIC") == 0) return L"PIC";
    if (_wcsicmp(extensionLabel.c_str(), L"HDR") == 0) return L"HDR";
    if (_wcsicmp(extensionLabel.c_str(), L"EXR") == 0) return L"EXR";
    if (_wcsicmp(extensionLabel.c_str(), L"SVG") == 0) return L"SVG";
    if (_wcsicmp(extensionLabel.c_str(), L"GIF") == 0) return L"GIF";
    if (_wcsicmp(extensionLabel.c_str(), L"BMP") == 0 || _wcsicmp(extensionLabel.c_str(), L"DIB") == 0 ||
        _wcsicmp(extensionLabel.c_str(), L"RLE") == 0) return L"BMP";
    if (_wcsicmp(extensionLabel.c_str(), L"TIF") == 0 || _wcsicmp(extensionLabel.c_str(), L"TIFF") == 0) return L"TIF";
    if (_wcsicmp(extensionLabel.c_str(), L"HEIC") == 0 || _wcsicmp(extensionLabel.c_str(), L"HEIF") == 0) return L"HEIC";
    if (_wcsicmp(extensionLabel.c_str(), L"AVIF") == 0) return L"AVIF";
    if (_wcsicmp(extensionLabel.c_str(), L"JXR") == 0 || _wcsicmp(extensionLabel.c_str(), L"WDP") == 0 ||
        _wcsicmp(extensionLabel.c_str(), L"HDP") == 0) return L"JXR";

    // Content classification fallbacks when extension name is unavailable through stream
    if (kind == RasterKind::Gif) return L"GIF";
    if (kind == RasterKind::Exr) return L"EXR";
    if (kind == RasterKind::RadianceHdr) return L"HDR";
    if (kind == RasterKind::Svg) return L"SVG";
    if (kind == RasterKind::Bmp) return L"BMP";
    if (kind == RasterKind::Tiff) return L"TIF";
    if (kind == RasterKind::Heic) return L"HEIC";
    if (kind == RasterKind::Avif) return L"AVIF";
    if (kind == RasterKind::Jxr) return L"JXR";
    if (kind == RasterKind::Webp) return L"WEBP";
    if (kind == RasterKind::Ico) return L"ICO";
    if (kind == RasterKind::Cr2) return L"CR2";
    if (kind == RasterKind::Cr3) return L"CR3";
    if (kind == RasterKind::Raf) return L"RAF";
    if (kind == RasterKind::Orf) return L"ORF";
    if (kind == RasterKind::Rw2) return L"RW2";
    if (kind == RasterKind::Nef) return L"NEF";
    if (kind == RasterKind::Arw) return L"ARW";
    if (kind == RasterKind::Dng) return L"DNG";
    if (kind == RasterKind::Pef) return L"PEF";
    if (kind == RasterKind::ThreeFr) return L"3FR";
    if (kind == RasterKind::Iiq) return L"IIQ";
    if (kind == RasterKind::Rwl) return L"RWL";
    return {};
}

HRESULT AddRequestedRasterBadge(HRESULT result, HBITMAP* bitmap,
    const std::wstring& badgeLabel) noexcept {
    if (SUCCEEDED(result) && bitmap && *bitmap && !badgeLabel.empty()) {
        fasticc::thumbnail_badge::Draw(*bitmap, badgeLabel);
    }
    return result;
}

std::uint16_t ReadLe16(const BYTE* p) noexcept {
    return static_cast<std::uint16_t>(p[0]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8u);
}

std::uint32_t ReadLe32(const BYTE* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
        (static_cast<std::uint32_t>(p[1]) << 8u) |
        (static_cast<std::uint32_t>(p[2]) << 16u) |
        (static_cast<std::uint32_t>(p[3]) << 24u);
}

std::uint64_t ReadLe64(const BYTE* p) noexcept {
    return static_cast<std::uint64_t>(ReadLe32(p)) |
        (static_cast<std::uint64_t>(ReadLe32(p + 4u)) << 32u);
}

std::uint16_t ReadBe16(const BYTE* p) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) << 8u) |
        static_cast<std::uint16_t>(p[1]);
}

std::uint32_t ReadBe32(const BYTE* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24u) |
        (static_cast<std::uint32_t>(p[1]) << 16u) |
        (static_cast<std::uint32_t>(p[2]) << 8u) |
        static_cast<std::uint32_t>(p[3]);
}

bool LooksLikeTga(const std::vector<BYTE>& encoded) noexcept {
    if (encoded.size() < 18u) return false;
    const BYTE colorMapType = encoded[1];
    const BYTE imageType = encoded[2];
    const UINT width = ReadLe16(encoded.data() + 12u);
    const UINT height = ReadLe16(encoded.data() + 14u);
    const BYTE depth = encoded[16];
    if (colorMapType != 0u || width == 0u || height == 0u) return false;
    if (imageType == 2u || imageType == 10u) return depth == 24u || depth == 32u;
    if (imageType == 3u || imageType == 11u) return depth == 8u;
    return false;
}


bool LooksLikeSvg(const std::vector<BYTE>& encoded) noexcept {
    if (encoded.size() < 5u) return false;
    std::size_t offset = 0u;
    if (encoded.size() >= 3u && encoded[0] == 0xefu && encoded[1] == 0xbbu && encoded[2] == 0xbfu) offset = 3u;
    const std::size_t limit = std::min<std::size_t>(encoded.size(), offset + 16384u);
    while (offset < limit && (encoded[offset] == ' ' || encoded[offset] == '\t' ||
           encoded[offset] == '\r' || encoded[offset] == '\n')) ++offset;
    if (offset >= limit || encoded[offset] != '<') return false;
    std::string head;
    try { head.assign(reinterpret_cast<const char*>(encoded.data() + offset), limit - offset); }
    catch (...) { return false; }
    const std::size_t svg = head.find("<svg");
    if (svg == std::string::npos || svg > 8192u) return false;
    const std::size_t end = svg + 4u;
    return end >= head.size() || head[end] == ' ' || head[end] == '\t' || head[end] == '\r' ||
        head[end] == '\n' || head[end] == '>';
}

bool ExtractTiffIccProfile(const std::vector<BYTE>& encoded, std::vector<BYTE>& profile) noexcept {
    profile.clear();
    if (encoded.size() < 8u) return false;
    const bool little = encoded[0] == 'I' && encoded[1] == 'I';
    const bool big = encoded[0] == 'M' && encoded[1] == 'M';
    if (!little && !big) return false;
    auto r16 = [&](const BYTE* p) noexcept -> std::uint16_t { return little ? ReadLe16(p) : ReadBe16(p); };
    auto r32 = [&](const BYTE* p) noexcept -> std::uint32_t { return little ? ReadLe32(p) : ReadBe32(p); };
    auto validProfile = [&](std::size_t pos, std::uint64_t bytes) noexcept -> bool {
        constexpr std::uint64_t kMaximumIccBytes = 64ull * 1024ull * 1024ull;
        if (bytes < 128u || bytes > kMaximumIccBytes || pos > encoded.size() ||
            bytes > encoded.size() - pos || bytes > SIZE_MAX) return false;
        try { profile.assign(encoded.begin() + static_cast<std::ptrdiff_t>(pos),
                             encoded.begin() + static_cast<std::ptrdiff_t>(pos + static_cast<std::size_t>(bytes))); }
        catch (...) { profile.clear(); return false; }
        if (profile.size() < 40u || std::memcmp(profile.data() + 36u, "acsp", 4u) != 0) {
            profile.clear();
            return false;
        }
        return true;
    };
    const std::uint16_t magic = r16(encoded.data() + 2u);
    if (magic == 42u) {
        const std::uint32_t ifd = r32(encoded.data() + 4u);
        if (ifd > encoded.size() || encoded.size() - static_cast<std::size_t>(ifd) < 2u) return false;
        const std::uint16_t count = r16(encoded.data() + ifd);
        std::size_t entry = static_cast<std::size_t>(ifd) + 2u;
        for (std::uint16_t i = 0u; i < count && entry + 12u <= encoded.size(); ++i, entry += 12u) {
            if (r16(encoded.data() + entry) != 34675u) continue;
            const std::uint16_t type = r16(encoded.data() + entry + 2u);
            const std::uint32_t valueCount = r32(encoded.data() + entry + 4u);
            if (type != 1u && type != 7u) return false;
            if (valueCount <= 4u) return validProfile(entry + 8u, valueCount);
            return validProfile(r32(encoded.data() + entry + 8u), valueCount);
        }
        return false;
    }
    if (magic == 43u && encoded.size() >= 16u && r16(encoded.data() + 4u) == 8u) {
        auto r64 = [&](const BYTE* p) noexcept -> std::uint64_t {
            if (little) return ReadLe64(p);
            return (static_cast<std::uint64_t>(ReadBe32(p)) << 32u) | ReadBe32(p + 4u);
        };
        const std::uint64_t ifd64 = r64(encoded.data() + 8u);
        if (ifd64 > encoded.size() || encoded.size() - static_cast<std::size_t>(ifd64) < 8u) return false;
        const std::size_t ifd = static_cast<std::size_t>(ifd64);
        const std::uint64_t count = r64(encoded.data() + ifd);
        std::size_t entry = ifd + 8u;
        for (std::uint64_t i = 0u; i < count && i < 65536u && entry + 20u <= encoded.size(); ++i, entry += 20u) {
            if (r16(encoded.data() + entry) != 34675u) continue;
            const std::uint16_t type = r16(encoded.data() + entry + 2u);
            const std::uint64_t valueCount = r64(encoded.data() + entry + 4u);
            if (type != 1u && type != 7u) return false;
            if (valueCount <= 8u) return validProfile(entry + 12u, valueCount);
            const std::uint64_t pos = r64(encoded.data() + entry + 12u);
            if (pos > SIZE_MAX) return false;
            return validProfile(static_cast<std::size_t>(pos), valueCount);
        }
    }
    return false;
}

bool ParseSvgNumber(std::string_view text, double& value) noexcept {
    value = 0.0;
    if (text.empty()) return false;
    std::string temp;
    try { temp.assign(text.data(), text.size()); } catch (...) { return false; }
    char* end = nullptr;
    const double number = std::strtod(temp.c_str(), &end);
    if (!end || end == temp.c_str() || !std::isfinite(number) || number <= 0.0) return false;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    std::string unit(end);
    while (!unit.empty() && (unit.back() == ' ' || unit.back() == '\t' ||
           unit.back() == '\r' || unit.back() == '\n')) unit.pop_back();
    double factor = 1.0;
    if (unit.empty() || unit == "px") factor = 1.0;
    else if (unit == "pt") factor = 96.0 / 72.0;
    else if (unit == "pc") factor = 16.0;
    else if (unit == "in") factor = 96.0;
    else if (unit == "cm") factor = 96.0 / 2.54;
    else if (unit == "mm") factor = 96.0 / 25.4;
    else if (unit == "q") factor = 96.0 / 101.6;
    else return false;  // percentages/font-relative lengths need a viewport context.
    value = number * factor;
    return std::isfinite(value) && value > 0.0;
}

bool ReadSvgAttribute(std::string_view tag, std::string_view name, std::string_view& value) noexcept {
    value = {};
    std::size_t pos = 0u;
    while ((pos = tag.find(name, pos)) != std::string_view::npos) {
        const bool leftOk = pos == 0u || tag[pos - 1u] == ' ' || tag[pos - 1u] == '\t' || tag[pos - 1u] == '\r' || tag[pos - 1u] == '\n';
        std::size_t p = pos + name.size();
        while (p < tag.size() && (tag[p] == ' ' || tag[p] == '\t' || tag[p] == '\r' || tag[p] == '\n')) ++p;
        if (!leftOk || p >= tag.size() || tag[p] != '=') { pos += name.size(); continue; }
        ++p;
        while (p < tag.size() && (tag[p] == ' ' || tag[p] == '\t' || tag[p] == '\r' || tag[p] == '\n')) ++p;
        if (p >= tag.size() || (tag[p] != '"' && tag[p] != '\'')) return false;
        const char quote = tag[p++];
        const std::size_t end = tag.find(quote, p);
        if (end == std::string_view::npos) return false;
        value = tag.substr(p, end - p);
        return true;
    }
    return false;
}

void ParseSvgIntrinsicSize(const std::vector<BYTE>& encoded, double& width, double& height) noexcept {
    width = 512.0;
    height = 512.0;
    const std::size_t limit = std::min<std::size_t>(encoded.size(), 32768u);
    std::string head;
    try { head.assign(reinterpret_cast<const char*>(encoded.data()), limit); } catch (...) { return; }
    const std::size_t svg = head.find("<svg");
    if (svg == std::string::npos) return;
    const std::size_t close = head.find('>', svg + 4u);
    if (close == std::string::npos) return;
    const std::string_view tag(head.data() + svg, close - svg + 1u);

    double viewWidth = 0.0, viewHeight = 0.0;
    std::string_view viewBox;
    if (ReadSvgAttribute(tag, "viewBox", viewBox)) {
        std::string normalized;
        try { normalized.assign(viewBox.data(), viewBox.size()); } catch (...) { return; }
        for (char& c : normalized) if (c == ',') c = ' ';
        const char* cursor = normalized.c_str();
        char* end = nullptr;
        double values[4]{};
        bool ok = true;
        for (int i = 0; i < 4; ++i) {
            while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r' || *cursor == '\n') ++cursor;
            values[i] = std::strtod(cursor, &end);
            if (!end || end == cursor || !std::isfinite(values[i])) { ok = false; break; }
            cursor = end;
        }
        if (ok && values[2] > 0.0 && values[3] > 0.0) {
            viewWidth = values[2];
            viewHeight = values[3];
        }
    }

    // CSS viewport width/height define the actual canvas. viewBox describes the
    // internal coordinate system and is only the size fallback when the viewport
    // is omitted. This also preserves a width/height ratio that differs from viewBox.
    std::string_view wText, hText;
    double w = 0.0, h = 0.0;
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

HRESULT RenderSvgThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                           HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || encoded.empty() || encoded.size() > UINT_MAX || !LooksLikeSvg(encoded)) {
        return E_INVALIDARG;
    }
    *bitmap = nullptr;
    double intrinsicWidth = 512.0, intrinsicHeight = 512.0;
    ParseSvgIntrinsicSize(encoded, intrinsicWidth, intrinsicHeight);
    const UINT edge = std::clamp(requestedEdge, 1u, kMaximumThumbnailEdge);
    const double sourceEdge = std::max(intrinsicWidth, intrinsicHeight);
    const double scale = sourceEdge > 0.0 ? static_cast<double>(edge) / sourceEdge : 1.0;
    // SVG is vector data: render directly at the Shell-requested size even when
    // the authored viewport is only 16x16/32x32, rather than returning a tiny
    // bitmap that Explorer must upscale.
    const UINT width = std::max(1u, static_cast<UINT>(std::min(16384.0, intrinsicWidth * scale) + 0.5));
    const UINT height = std::max(1u, static_cast<UINT>(std::min(16384.0, intrinsicHeight * scale) + 0.5));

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
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3dDevice, &featureLevel, &d3dContext);
    if (FAILED(hr)) {
        SafeRelease(d3dContext);
        SafeRelease(d3dDevice);
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3dDevice, &featureLevel, &d3dContext);
    }
    if (SUCCEEDED(hr)) hr = d3dDevice->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
    D2D1_FACTORY_OPTIONS factoryOptions{};
    if (SUCCEEDED(hr)) hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory1), &factoryOptions, reinterpret_cast<void**>(&d2dFactory));
    if (SUCCEEDED(hr)) hr = d2dFactory->CreateDevice(dxgiDevice, &d2dDevice);
    if (SUCCEEDED(hr)) hr = d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContextBase);
    if (SUCCEEDED(hr)) hr = d2dContextBase->QueryInterface(IID_PPV_ARGS(&d2dContext));
    const D2D1_BITMAP_PROPERTIES1 targetProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    if (SUCCEEDED(hr)) hr = d2dContext->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0u, &targetProps, &target);
    if (SUCCEEDED(hr)) {
        svgStream = SHCreateMemStream(encoded.data(), static_cast<UINT>(encoded.size()));
        if (!svgStream) hr = E_OUTOFMEMORY;
    }
    // Keep the SVG document in its authored viewport and fit that viewport into
    // Explorer's requested bitmap with one uniform vector transform. Passing the
    // thumbnail dimensions as the SVG viewport makes root width/height content
    // draw at authored pixel size and clips large canvases. No intermediate raster
    // is created: even tiny SVGs are rendered as vectors at the requested size.
    const FLOAT documentWidth = static_cast<FLOAT>(std::clamp(intrinsicWidth, 1.0, 16384.0));
    const FLOAT documentHeight = static_cast<FLOAT>(std::clamp(intrinsicHeight, 1.0, 16384.0));
    if (SUCCEEDED(hr)) hr = d2dContext->CreateSvgDocument(
        svgStream, D2D1::SizeF(documentWidth, documentHeight), &svg);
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
    if (SUCCEEDED(hr)) hr = d2dContext->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0u, &stagingProps, &staging);
    if (SUCCEEDED(hr)) hr = staging->CopyFromBitmap(nullptr, target, nullptr);
    D2D1_MAPPED_RECT mapped{};
    bool mappedOk = false;
    if (SUCCEEDED(hr)) {
        hr = staging->Map(D2D1_MAP_OPTIONS_READ, &mapped);
        mappedOk = SUCCEEDED(hr);
    }
    std::vector<BYTE> pixels;
    std::size_t bytes = 0u;
    if (SUCCEEDED(hr) && CheckedBgraBytes(width, height, bytes)) {
        try { pixels.resize(bytes); } catch (...) { hr = E_OUTOFMEMORY; }
    }
    if (SUCCEEDED(hr)) {
        const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
        for (UINT y = 0u; y < height; ++y) {
            std::memcpy(pixels.data() + static_cast<std::size_t>(y) * rowBytes,
                        mapped.bits + static_cast<std::size_t>(y) * mapped.pitch, rowBytes);
        }
    }
    if (mappedOk) staging->Unmap();
    if (SUCCEEDED(hr)) hr = CreateBitmap(pixels, width, height, bitmap);

    SafeRelease(svgStream);
    SafeRelease(svg);
    SafeRelease(staging);
    SafeRelease(target);
    SafeRelease(d2dContext);
    SafeRelease(d2dContextBase);
    SafeRelease(d2dDevice);
    SafeRelease(d2dFactory);
    SafeRelease(dxgiDevice);
    SafeRelease(d3dContext);
    SafeRelease(d3dDevice);
    return hr;
}

RasterKind DetectRasterKind(const std::vector<BYTE>& encoded) noexcept {
    if (encoded.size() < 4u) return RasterKind::Unknown;
    if (encoded.size() >= 6u &&
        (std::memcmp(encoded.data(), "GIF87a", 6u) == 0 ||
         std::memcmp(encoded.data(), "GIF89a", 6u) == 0)) return RasterKind::Gif;
    if (encoded[0] == 0xffu && encoded[1] == 0xd8u) return RasterKind::Jpeg;

    // ISO base media format / ftyp
    if (encoded.size() >= 12u && std::memcmp(encoded.data() + 4u, "ftyp", 4u) == 0) {
        if (std::memcmp(encoded.data() + 8u, "crx ", 4u) == 0) return RasterKind::Cr3;
        if (std::memcmp(encoded.data() + 8u, "avif", 4u) == 0 ||
            std::memcmp(encoded.data() + 8u, "avis", 4u) == 0) return RasterKind::Avif;
        if (std::memcmp(encoded.data() + 8u, "heic", 4u) == 0 ||
            std::memcmp(encoded.data() + 8u, "heix", 4u) == 0 ||
            std::memcmp(encoded.data() + 8u, "mif1", 4u) == 0 ||
            std::memcmp(encoded.data() + 8u, "msf1", 4u) == 0) return RasterKind::Heic;
    }

    // PNG
    if (encoded.size() >= 8u && std::memcmp(encoded.data(), "\x89PNG\r\n\x1a\n", 8u) == 0) return RasterKind::Png;

    // BMP
    if (encoded.size() >= 2u && encoded[0] == 'B' && encoded[1] == 'M') return RasterKind::Bmp;

    // WEBP
    if (encoded.size() >= 12u && std::memcmp(encoded.data(), "RIFF", 4u) == 0 &&
        std::memcmp(encoded.data() + 8u, "WEBP", 4u) == 0) return RasterKind::Webp;

    // ICO
    if (encoded.size() >= 4u && encoded[0] == 0 && encoded[1] == 0 &&
        encoded[2] == 1 && encoded[3] == 0) return RasterKind::Ico;

    // JXR
    if (encoded.size() >= 3u && encoded[0] == 0x49 && encoded[1] == 0x49 && encoded[2] == 0xbc) return RasterKind::Jxr;

    // Fuji RAF
    if (encoded.size() >= 16u && std::memcmp(encoded.data(), "FUJIFILMCCD-RAW ", 16u) == 0) return RasterKind::Raf;

    // Olympus ORF
    if (encoded.size() >= 4u && encoded[0] == 'I' && encoded[1] == 'I' && encoded[2] == 'R' &&
        (encoded[3] == 'O' || encoded[3] == 'S')) return RasterKind::Orf;

    // Panasonic RW2
    if (encoded.size() >= 4u && encoded[0] == 'I' && encoded[1] == 'I' && encoded[2] == 0x55 && encoded[3] == 0u) return RasterKind::Rw2;

    // Canon CR2
    if (encoded.size() >= 10u && encoded[0] == 'I' && encoded[1] == 'I' && encoded[2] == 42u &&
        encoded[8] == 'C' && encoded[9] == 'R') return RasterKind::Cr2;

    const bool littleTiff = encoded[0] == 'I' && encoded[1] == 'I' &&
        ((encoded[2] == 42u && encoded[3] == 0u) || (encoded[2] == 43u && encoded[3] == 0u));
    const bool bigTiff = encoded[0] == 'M' && encoded[1] == 'M' &&
        ((encoded[2] == 0u && encoded[3] == 42u) || (encoded[2] == 0u && encoded[3] == 43u));
    if (littleTiff || bigTiff) {
        auto contains = [&](const char* str) -> bool {
            const std::size_t len = std::strlen(str);
            if (encoded.size() < len) return false;
            const auto it = std::search(encoded.begin(), encoded.end(), str, str + len);
            return it != encoded.end();
        };
        if (contains("NIKON") || contains("Nikon")) return RasterKind::Nef;
        if (contains("SONY") || contains("Sony")) return RasterKind::Arw;
        if (contains("PENTAX") || contains("Pentax")) return RasterKind::Pef;
        if (contains("HASSELBLAD") || contains("Hasselblad")) return RasterKind::ThreeFr;
        if (contains("Phase One")) return RasterKind::Iiq;
        if (contains("LEICA") || contains("Leica")) return RasterKind::Rwl;
        if (contains("DNG") || contains("Adobe")) return RasterKind::Dng;
        return RasterKind::Tiff;
    }
    if (encoded[0] == 0x76u && encoded[1] == 0x2fu &&
        encoded[2] == 0x31u && encoded[3] == 0x01u) return RasterKind::Exr;
    if ((encoded.size() >= 10u && std::memcmp(encoded.data(), "#?RADIANCE", 10u) == 0) ||
        (encoded.size() >= 6u && std::memcmp(encoded.data(), "#?RGBE", 6u) == 0)) {
        return RasterKind::RadianceHdr;
    }
    if (encoded[0] == 0x80u && encoded[1] == 0xe8u &&
        encoded[2] == 0x00u && encoded[3] == 0x00u) return RasterKind::Pxr;
    if (encoded[0] == 'F' && encoded[1] == 'O' && encoded[2] == 'R' && encoded[3] == 'M') {
        return RasterKind::Iff;
    }
    if (encoded[0] == 0xc5u && encoded[1] == 0xd0u &&
        encoded[2] == 0xd3u && encoded[3] == 0xc6u) return RasterKind::Eps;
    if (LooksLikeTga(encoded)) return RasterKind::Tga;
    if (LooksLikeSvg(encoded)) return RasterKind::Svg;
    return RasterKind::Unknown;
}

bool IsJpegCmyk(const std::vector<BYTE>& encoded) noexcept {
    if (encoded.size() < 4u || encoded[0] != 0xffu || encoded[1] != 0xd8u) return false;
    std::size_t offset = 2u;
    while (offset + 3u < encoded.size()) {
        while (offset < encoded.size() && encoded[offset] != 0xffu) ++offset;
        while (offset < encoded.size() && encoded[offset] == 0xffu) ++offset;
        if (offset >= encoded.size()) break;
        const BYTE marker = encoded[offset++];
        if (marker == 0xd9u || marker == 0xdau) break;
        if (marker == 0x01u || (marker >= 0xd0u && marker <= 0xd7u)) continue;
        if (offset + 2u > encoded.size()) break;
        const UINT length = (static_cast<UINT>(encoded[offset]) << 8u) | encoded[offset + 1u];
        if (length < 2u || offset + length > encoded.size()) break;
        const bool sof = (marker >= 0xc0u && marker <= 0xcfu &&
            marker != 0xc4u && marker != 0xc8u && marker != 0xccu);
        if (sof && length >= 8u) {
            return encoded[offset + 7u] == 4u;
        }
        offset += length;
    }
    return false;
}

bool IsTiffCmyk(const std::vector<BYTE>& encoded) noexcept {
    if (encoded.size() < 8u) return false;
    const bool little = encoded[0] == 'I' && encoded[1] == 'I';
    const bool big = encoded[0] == 'M' && encoded[1] == 'M';
    if (!little && !big) return false;
    auto r16 = [&](const BYTE* p) noexcept -> std::uint16_t { return little ? ReadLe16(p) : ReadBe16(p); };
    auto r32 = [&](const BYTE* p) noexcept -> std::uint32_t { return little ? ReadLe32(p) : ReadBe32(p); };
    const std::uint16_t magic = r16(encoded.data() + 2u);
    if (magic == 42u) {
        const std::uint32_t ifd = r32(encoded.data() + 4u);
        if (ifd > encoded.size() || encoded.size() - ifd < 2u) return false;
        const std::uint16_t count = r16(encoded.data() + ifd);
        std::size_t entry = static_cast<std::size_t>(ifd) + 2u;
        for (std::uint16_t i = 0u; i < count && entry + 12u <= encoded.size(); ++i, entry += 12u) {
            const std::uint16_t tag = r16(encoded.data() + entry);
            const std::uint16_t type = r16(encoded.data() + entry + 2u);
            const std::uint32_t valueCount = r32(encoded.data() + entry + 4u);
            if (tag == 262u && type == 3u && valueCount >= 1u) {
                return r16(encoded.data() + entry + 8u) == 5u;
            }
        }
        return false;
    }
    if (magic == 43u && encoded.size() >= 16u && r16(encoded.data() + 4u) == 8u) {
        auto r64 = [&](const BYTE* p) noexcept -> std::uint64_t {
            if (little) return ReadLe64(p);
            return (static_cast<std::uint64_t>(ReadBe32(p)) << 32u) | ReadBe32(p + 4u);
        };
        const std::uint64_t ifd64 = r64(encoded.data() + 8u);
        if (ifd64 > encoded.size() || encoded.size() - static_cast<std::size_t>(ifd64) < 8u) return false;
        const std::size_t ifd = static_cast<std::size_t>(ifd64);
        const std::uint64_t count = r64(encoded.data() + ifd);
        std::size_t entry = ifd + 8u;
        for (std::uint64_t i = 0u; i < count && i < 65536u && entry + 20u <= encoded.size(); ++i, entry += 20u) {
            const std::uint16_t tag = r16(encoded.data() + entry);
            const std::uint16_t type = r16(encoded.data() + entry + 2u);
            const std::uint64_t valueCount = r64(encoded.data() + entry + 4u);
            if (tag == 262u && type == 3u && valueCount >= 1u) {
                return r16(encoded.data() + entry + 12u) == 5u;
            }
        }
    }
    return false;
}

bool IsJpegCmykStream(IStream* stream, bool& cmyk) noexcept {
    cmyk = false;
    if (!stream) return false;
    std::uint64_t size = 0u;
    if (FAILED(GetStreamSize(stream, size)) || size < 4u) return false;
    BYTE soi[2]{};
    if (FAILED(ReadStreamAt(stream, 0u, soi, 2u)) || soi[0] != 0xffu || soi[1] != 0xd8u) return false;
    std::uint64_t offset = 2u;
    for (unsigned int markerCount = 0u; markerCount < 4096u && offset + 1u < size; ++markerCount) {
        BYTE value = 0u;
        do {
            if (FAILED(ReadStreamAt(stream, offset++, &value, 1u))) return false;
        } while (value != 0xffu && offset < size);
        if (value != 0xffu) return false;
        do {
            if (offset >= size || FAILED(ReadStreamAt(stream, offset++, &value, 1u))) return false;
        } while (value == 0xffu);
        const BYTE jpegMarker = value;
        if (jpegMarker == 0xd9u || jpegMarker == 0xdau) return false;
        if (jpegMarker == 0x01u || (jpegMarker >= 0xd0u && jpegMarker <= 0xd7u)) continue;
        BYTE lengthBytes[2]{};
        if (offset + 2u > size || FAILED(ReadStreamAt(stream, offset, lengthBytes, 2u))) return false;
        const std::uint16_t length = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(lengthBytes[0]) << 8u) | lengthBytes[1]);
        if (length < 2u || offset + length > size) return false;
        const bool sof = (jpegMarker >= 0xc0u && jpegMarker <= 0xcfu &&
            jpegMarker != 0xc4u && jpegMarker != 0xc8u && jpegMarker != 0xccu);
        if (sof) {
            if (length < 8u) return false;
            BYTE components = 0u;
            if (FAILED(ReadStreamAt(stream, offset + 7u, &components, 1u))) return false;
            cmyk = components == 4u;
            return true;
        }
        offset += length;
    }
    return false;
}

bool IsTiffCmykStream(IStream* stream, bool& cmyk) noexcept {
    cmyk = false;
    if (!stream) return false;
    std::uint64_t size = 0u;
    BYTE header[16]{};
    if (FAILED(GetStreamSize(stream, size)) || size < 8u ||
        FAILED(ReadStreamAt(stream, 0u, header,
            static_cast<ULONG>(std::min<std::uint64_t>(size, sizeof(header)))))) {
        return false;
    }
    const bool little = header[0] == 'I' && header[1] == 'I';
    const bool big = header[0] == 'M' && header[1] == 'M';
    if (!little && !big) return false;
    auto r16 = [&](const BYTE* p) noexcept -> std::uint16_t {
        return little ? ReadLe16(p) : ReadBe16(p);
    };
    auto r32 = [&](const BYTE* p) noexcept -> std::uint32_t {
        return little ? ReadLe32(p) : ReadBe32(p);
    };
    const std::uint16_t magic = r16(header + 2u);
    if (magic == 42u) {
        const std::uint64_t ifd = r32(header + 4u);
        BYTE countBytes[2]{};
        if (ifd + 2u > size || FAILED(ReadStreamAt(stream, ifd, countBytes, 2u))) return false;
        const std::uint16_t count = r16(countBytes);
        for (std::uint32_t i = 0u; i < count; ++i) {
            const std::uint64_t position = ifd + 2u + static_cast<std::uint64_t>(i) * 12u;
            BYTE entry[12]{};
            if (position + sizeof(entry) > size ||
                FAILED(ReadStreamAt(stream, position, entry, static_cast<ULONG>(sizeof(entry))))) {
                return false;
            }
            if (r16(entry) != 262u) continue;
            if (r16(entry + 2u) != 3u || r32(entry + 4u) < 1u) return false;
            cmyk = r16(entry + 8u) == 5u;
            return true;
        }
        return false;
    }
    if (magic == 43u && size >= 16u && r16(header + 4u) == 8u) {
        auto r64 = [&](const BYTE* p) noexcept -> std::uint64_t {
            return little ? ReadLe64(p) :
                ((static_cast<std::uint64_t>(ReadBe32(p)) << 32u) | ReadBe32(p + 4u));
        };
        const std::uint64_t ifd = r64(header + 8u);
        BYTE countBytes[8]{};
        if (ifd + 8u > size || FAILED(ReadStreamAt(stream, ifd, countBytes, 8u))) return false;
        const std::uint64_t count = r64(countBytes);
        for (std::uint64_t i = 0u; i < count && i < 65536u; ++i) {
            const std::uint64_t position = ifd + 8u + i * 20u;
            BYTE entry[20]{};
            if (position + sizeof(entry) > size ||
                FAILED(ReadStreamAt(stream, position, entry, static_cast<ULONG>(sizeof(entry))))) {
                return false;
            }
            if (r16(entry) != 262u) continue;
            if (r16(entry + 2u) != 3u || r64(entry + 4u) < 1u) return false;
            cmyk = r16(entry + 12u) == 5u;
            return true;
        }
    }
    return false;
}

bool ExtractTiffIccProfile(IStream* stream, std::vector<BYTE>& profile) noexcept {
    profile.clear();
    if (!stream) return false;
    BYTE header[16]{};
    std::uint64_t size = 0u;
    if (FAILED(GetStreamSize(stream, size)) || size < 8u ||
        FAILED(ReadStreamAt(stream, 0u, header, static_cast<ULONG>(std::min<std::uint64_t>(size, sizeof(header)))))) {
        return false;
    }
    const bool little = header[0] == 'I' && header[1] == 'I';
    const bool big = header[0] == 'M' && header[1] == 'M';
    if (!little && !big) return false;
    auto r16 = [&](const BYTE* p) noexcept -> std::uint16_t { return little ? ReadLe16(p) : ReadBe16(p); };
    auto r32 = [&](const BYTE* p) noexcept -> std::uint32_t { return little ? ReadLe32(p) : ReadBe32(p); };
    auto readProfile = [&](std::uint64_t position, std::uint64_t bytes) noexcept -> bool {
        constexpr std::uint64_t kMaximumIccBytes = 64ull * 1024ull * 1024ull;
        if (bytes < 128u || bytes > kMaximumIccBytes || position > size || bytes > size - position || bytes > SIZE_MAX) return false;
        try { profile.resize(static_cast<std::size_t>(bytes)); } catch (...) { return false; }
        if (FAILED(ReadStreamAt(stream, position, profile.data(), static_cast<ULONG>(bytes)))) {
            profile.clear();
            return false;
        }
        if (profile.size() < 40u || std::memcmp(profile.data() + 36u, "acsp", 4u) != 0) {
            profile.clear();
            return false;
        }
        return true;
    };
    const std::uint16_t magic = r16(header + 2u);
    if (magic == 42u) {
        const std::uint64_t ifd = r32(header + 4u);
        BYTE countBytes[2]{};
        if (ifd + 2u > size || FAILED(ReadStreamAt(stream, ifd, countBytes, 2u))) return false;
        const std::uint16_t count = r16(countBytes);
        for (std::uint32_t i = 0u; i < count; ++i) {
            const std::uint64_t position = ifd + 2u + static_cast<std::uint64_t>(i) * 12u;
            BYTE entry[12]{};
            if (position + sizeof(entry) > size || FAILED(ReadStreamAt(stream, position, entry, static_cast<ULONG>(sizeof(entry))))) return false;
            if (r16(entry) != 34675u) continue;
            const std::uint16_t type = r16(entry + 2u);
            const std::uint64_t countValue = r32(entry + 4u);
            if (type != 1u && type != 7u) return false;
            if (countValue <= 4u) {
                if (countValue < 128u) return false;
                return false;
            }
            return readProfile(r32(entry + 8u), countValue);
        }
        return false;
    }
    if (magic == 43u && size >= 16u && r16(header + 4u) == 8u) {
        auto r64 = [&](const BYTE* p) noexcept -> std::uint64_t {
            return little ? ReadLe64(p) :
                ((static_cast<std::uint64_t>(ReadBe32(p)) << 32u) | ReadBe32(p + 4u));
        };
        const std::uint64_t ifd = r64(header + 8u);
        BYTE countBytes[8]{};
        if (ifd > size || size - ifd < 8u || FAILED(ReadStreamAt(stream, ifd, countBytes, 8u))) return false;
        const std::uint64_t count = std::min<std::uint64_t>(r64(countBytes), 65536u);
        for (std::uint64_t i = 0u; i < count; ++i) {
            const std::uint64_t position = ifd + 8u + i * 20u;
            BYTE entry[20]{};
            if (position + sizeof(entry) > size || FAILED(ReadStreamAt(stream, position, entry, static_cast<ULONG>(sizeof(entry))))) return false;
            if (r16(entry) != 34675u) continue;
            const std::uint16_t type = r16(entry + 2u);
            const std::uint64_t countValue = r64(entry + 4u);
            if (type != 1u && type != 7u) return false;
            if (countValue <= 8u) return false;
            return readProfile(r64(entry + 12u), countValue);
        }
    }
    return false;
}

constexpr CLSID kWindowsPhotoThumbnailClsid = {
    0xc7657c4a, 0x9f68, 0x40fa, {0xa4, 0xdf, 0x96, 0xbc, 0x08, 0xeb, 0x35, 0x51}};

HRESULT RenderWindowsPhotoThumbnail(IStream* sourceStream, UINT requestedEdge,
                                    HBITMAP* bitmap, WTS_ALPHATYPE* alphaType) noexcept {
    if (!bitmap || !alphaType || requestedEdge == 0u || !sourceStream) return E_INVALIDARG;
    *bitmap = nullptr;
    *alphaType = WTSAT_RGB;
    HRESULT hr = RewindStream(sourceStream);
    if (FAILED(hr)) return hr;
    IThumbnailProvider* provider = nullptr;
    IInitializeWithStream* initialize = nullptr;
    hr = CoCreateInstance(kWindowsPhotoThumbnailClsid, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&provider));
    if (SUCCEEDED(hr)) hr = provider->QueryInterface(IID_PPV_ARGS(&initialize));
    if (SUCCEEDED(hr)) hr = initialize->Initialize(sourceStream, STGM_READ);
    if (SUCCEEDED(hr)) hr = provider->GetThumbnail(requestedEdge, bitmap, alphaType);
    SafeRelease(initialize);
    SafeRelease(provider);
    RewindStream(sourceStream);
    return hr;
}

HRESULT RenderJpegThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                            HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || encoded.empty()) return E_INVALIDARG;
    *bitmap = nullptr;
    const UINT boundedEdge = std::clamp(requestedEdge, 1u, kMaximumThumbnailEdge);

    // Do not use the Windows/WIC JPEG decoder here. The reason Qiewer owns CMYK
    // JPEG thumbnails is precisely that the stock JPEG path can switch color
    // interpretation across Explorer thumbnail-size buckets. Decode CMYK/YCCK
    // samples with libjpeg-turbo at a DCT-scaled size, then use WIC only as a
    // color-transform/scaler after the JPEG has already been decoded.
    fasticc::FastJpegDecodeResult decoded;
    std::wstring decodeError;
    if (!fasticc::DecodeJpegFastMemory(encoded, boundedEdge, {}, decoded, &decodeError) ||
        !decoded.cmyk || decoded.width == 0u || decoded.height == 0u ||
        decoded.cmykPixels.empty()) {
        return WINCODEC_ERR_BADIMAGE;
    }

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;

    std::vector<BYTE> srgb;
    bool converted = false;

    // Valid embedded CMYK ICC wins. Invalid/mismatched ICC is deliberately
    // non-fatal so malformed metadata can never make a JPEG unviewable.
    if (IccProfileIsCmyk(decoded.iccProfile)) {
        converted = SUCCEEDED(ConvertIccCmykToSrgb(
            factory, decoded.width, decoded.height, decoded.cmykPixels,
            decoded.iccProfile, srgb));
    }

    if (!converted) {
        const std::vector<BYTE>& fallback = SafeDefaultCmykProfile();
        if (!fallback.empty()) {
            converted = SUCCEEDED(ConvertIccCmykToSrgb(
                factory, decoded.width, decoded.height, decoded.cmykPixels,
                fallback, srgb));
        }
    }

    if (!converted) {
        hr = ConvertCmykFallback(
            decoded.width, decoded.height, decoded.cmykPixels, srgb);
        converted = SUCCEEDED(hr);
    }

    UINT outputWidth = 0u;
    UINT outputHeight = 0u;
    std::vector<BYTE> resized;
    if (converted) {
        hr = ResizeBgra(factory, decoded.width, decoded.height, srgb, boundedEdge,
                        outputWidth, outputHeight, resized);
    } else if (SUCCEEDED(hr)) {
        hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }

    if (SUCCEEDED(hr) && !resized.empty()) {
        hr = CreateBitmap(resized, outputWidth, outputHeight, bitmap);
    }

    SafeRelease(factory);
    return hr;
}

HRESULT RenderCmykTiffThumbnail(IStream* sourceStream, UINT requestedEdge,
                                HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || !sourceStream) return E_INVALIDARG;
    *bitmap = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICStream* wicStream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* cmykConverter = nullptr;
    IWICBitmapSource* cmykSource = nullptr;

    std::vector<BYTE> icc;
    ExtractTiffIccProfile(sourceStream, icc);
    HRESULT hr = RewindStream(sourceStream);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                             IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&wicStream);
    if (SUCCEEDED(hr)) hr = wicStream->InitializeFromIStream(sourceStream);
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromStream(
        wicStream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0u, &frame);
    UINT width = 0u, height = 0u;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);

    WICPixelFormatGUID pixelFormat{};
    if (SUCCEEDED(hr)) hr = frame->GetPixelFormat(&pixelFormat);
    if (SUCCEEDED(hr) && IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppCMYK)) {
        cmykSource = frame;
        cmykSource->AddRef();
    } else if (SUCCEEDED(hr)) {
        hr = factory->CreateFormatConverter(&cmykConverter);
        BOOL canConvert = FALSE;
        if (SUCCEEDED(hr)) hr = cmykConverter->CanConvert(pixelFormat, GUID_WICPixelFormat32bppCMYK, &canConvert);
        if (SUCCEEDED(hr) && !canConvert) hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        if (SUCCEEDED(hr)) hr = cmykConverter->Initialize(
            frame, GUID_WICPixelFormat32bppCMYK, WICBitmapDitherTypeNone,
            nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(hr)) {
            cmykSource = cmykConverter;
            cmykSource->AddRef();
        }
    }

    UINT outputWidth = 0u, outputHeight = 0u;
    if (SUCCEEDED(hr)) {
        ComputeOutputSize(width, height, requestedEdge, outputWidth, outputHeight);
        if (outputWidth == 0u || outputHeight == 0u) hr = WINCODEC_ERR_BADIMAGE;
    }

    // Normalize the source profile now, but always scale canonical CMYK samples
    // before the ICC transform. Some WIC TIFF codecs change their lazy
    // transform path at large requested sizes; keeping one order makes every
    // Explorer size bucket use the same CMYK convention and avoids inversion.
    // TIFF tag 34675 is authoritative. WIC may synthesize an EXIF/RGB context
    // for an unprofiled separated image; treating that as CMYK makes the output
    // black or swaps channels, so unprofiled TIFF uses the explicit fallback.

    if (SUCCEEDED(hr)) {
        std::vector<BYTE> cmyk;
        hr = SampleCmykPixels(cmykSource, width, height,
            outputWidth, outputHeight, cmyk);
        std::vector<BYTE> srgb;
        HRESULT colorHr = SUCCEEDED(hr) && IccProfileIsCmyk(icc)
            ? ConvertIccCmykToSrgb(factory, outputWidth, outputHeight, cmyk, icc, srgb)
            : E_FAIL;
        if (FAILED(colorHr) || srgb.empty()) {
            // No embedded CMYK profile: keep the documented WIC C,M,Y,K byte
            // order and use a deterministic subtractive preview. Do not attach a
            // machine-specific print profile whose sample convention may differ.
            colorHr = ConvertCmykFallback(outputWidth, outputHeight, cmyk, srgb);
        }
        hr = colorHr;
        if (SUCCEEDED(hr) && !srgb.empty()) hr = CreateBitmap(srgb, outputWidth, outputHeight, bitmap);
    }

    SafeRelease(cmykSource);
    SafeRelease(cmykConverter);
    SafeRelease(frame);
    SafeRelease(decoder);
    SafeRelease(wicStream);
    SafeRelease(factory);
    RewindStream(sourceStream);
    return hr;
}

HRESULT RenderCmykTiffThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                                HBITMAP* bitmap) noexcept {
    if (encoded.empty() || encoded.size() > UINT_MAX) return E_INVALIDARG;
    IStream* stream = SHCreateMemStream(encoded.data(), static_cast<UINT>(encoded.size()));
    if (!stream) return E_OUTOFMEMORY;
    const HRESULT hr = RenderCmykTiffThumbnail(stream, requestedEdge, bitmap);
    SafeRelease(stream);
    return hr;
}

HRESULT RenderTiffThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                            HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || encoded.empty() || encoded.size() > UINT_MAX) {
        return E_INVALIDARG;
    }
    *bitmap = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICStream* memoryStream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICColorContext* sourceContext = nullptr;
    IWICColorContext* srgbContext = nullptr;
    IWICColorTransform* transform = nullptr;
    IWICFormatConverter* converter = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICBitmapSource* displaySource = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&memoryStream);
    if (SUCCEEDED(hr)) hr = memoryStream->InitializeFromMemory(
        const_cast<BYTE*>(encoded.data()), static_cast<DWORD>(encoded.size()));
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromStream(
        memoryStream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0u, &frame);

    UINT width = 0u;
    UINT height = 0u;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
    UINT outputWidth = 0u;
    UINT outputHeight = 0u;
    if (SUCCEEDED(hr)) {
        ComputeOutputSize(width, height, requestedEdge, outputWidth, outputHeight);
        if (outputWidth == 0u || outputHeight == 0u) hr = WINCODEC_ERR_BADIMAGE;
    }

    // WIC's TIFF decoder can expose CMYK/YCCK pixels correctly but Explorer's
    // stock thumbnail path does not consistently apply the embedded ICC profile.
    // Force a color-managed source into sRGB before scaling it for the Shell.
    if (SUCCEEDED(hr)) {
        const HRESULT contextHr = GetPreferredFrameColorContext(factory, frame, &sourceContext);
        if (FAILED(contextHr)) SafeRelease(sourceContext);
    }
    if (SUCCEEDED(hr) && sourceContext) {
        HRESULT colorHr = CreateSrgbContext(factory, &srgbContext);
        if (SUCCEEDED(colorHr)) colorHr = factory->CreateColorTransformer(&transform);
        if (SUCCEEDED(colorHr)) colorHr = transform->Initialize(
            frame, sourceContext, srgbContext, GUID_WICPixelFormat32bppPBGRA);
        if (SUCCEEDED(colorHr)) {
            displaySource = transform;
            displaySource->AddRef();
        }
    }
    if (SUCCEEDED(hr) && !displaySource) {
        hr = factory->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr)) hr = converter->Initialize(
            frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
            nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(hr)) {
            displaySource = converter;
            displaySource->AddRef();
        }
    }
    if (SUCCEEDED(hr) && (outputWidth != width || outputHeight != height)) {
        hr = factory->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(hr)) hr = scaler->Initialize(
            displaySource, outputWidth, outputHeight, WICBitmapInterpolationModeFant);
        if (SUCCEEDED(hr)) {
            SafeRelease(displaySource);
            displaySource = scaler;
            displaySource->AddRef();
        }
    }

    std::vector<BYTE> pixels;
    if (SUCCEEDED(hr)) hr = CopyPixels(displaySource, outputWidth, outputHeight, pixels);
    if (SUCCEEDED(hr)) hr = CreateBitmap(pixels, outputWidth, outputHeight, bitmap);

    SafeRelease(displaySource);
    SafeRelease(scaler);
    SafeRelease(converter);
    SafeRelease(transform);
    SafeRelease(srgbContext);
    SafeRelease(sourceContext);
    SafeRelease(frame);
    SafeRelease(decoder);
    SafeRelease(memoryStream);
    SafeRelease(factory);
    return hr;
}

HRESULT RenderDecodedBgraThumbnail(UINT width, UINT height, const std::vector<BYTE>& pixels,
                                   UINT requestedEdge, HBITMAP* bitmap) noexcept {
    if (!bitmap || width == 0u || height == 0u || pixels.empty()) return E_INVALIDARG;
    *bitmap = nullptr;
    std::size_t expected = 0u;
    if (!CheckedBgraBytes(width, height, expected) || pixels.size() < expected) return E_INVALIDARG;

    // TGA/PXR/IFF decoders produce straight BGRA. WIC's resize path below is
    // explicitly PBGRA, so premultiply before scaling to avoid dark/dirty halos
    // on translucent edges.
    std::vector<BYTE> premultiplied;
    try { premultiplied.assign(pixels.begin(), pixels.begin() + static_cast<std::ptrdiff_t>(expected)); }
    catch (...) { return E_OUTOFMEMORY; }
    for (std::size_t offset = 0u; offset < expected; offset += 4u) {
        const UINT alpha = premultiplied[offset + 3u];
        premultiplied[offset + 0u] = static_cast<BYTE>((premultiplied[offset + 0u] * alpha + 127u) / 255u);
        premultiplied[offset + 1u] = static_cast<BYTE>((premultiplied[offset + 1u] * alpha + 127u) / 255u);
        premultiplied[offset + 2u] = static_cast<BYTE>((premultiplied[offset + 2u] * alpha + 127u) / 255u);
    }

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) return FAILED(hr) ? hr : E_FAIL;
    std::vector<BYTE> resized;
    UINT outputWidth = 0u;
    UINT outputHeight = 0u;
    hr = ResizeBgra(factory, width, height, premultiplied, requestedEdge, outputWidth, outputHeight, resized);
    SafeRelease(factory);
    if (FAILED(hr)) return hr;
    return CreateBitmap(resized, outputWidth, outputHeight, bitmap);
}

HRESULT RenderPxrThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                           HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || encoded.size() < 1024u ||
        encoded[0] != 0x80u || encoded[1] != 0xe8u || encoded[2] != 0u || encoded[3] != 0u) {
        return WINCODEC_ERR_BADIMAGE;
    }
    const UINT height = ReadLe16(encoded.data() + 416u);
    const UINT width = ReadLe16(encoded.data() + 418u);
    const UINT mode0 = ReadLe16(encoded.data() + 424u);
    const UINT mode1 = ReadLe16(encoded.data() + 426u);
    if (width == 0u || height == 0u || mode0 != 14u || mode1 != 2u) {
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(width) * height;
    const std::uint64_t required = 1024ull + pixelCount * 3ull;
    if (pixelCount == 0u || pixelCount > kMaximumExrPixels || required > encoded.size()) {
        return WINCODEC_ERR_BADIMAGE;
    }
    std::size_t bytes = 0u;
    if (!CheckedBgraBytes(width, height, bytes)) return E_OUTOFMEMORY;
    std::vector<BYTE> pixels;
    try { pixels.resize(bytes); } catch (...) { return E_OUTOFMEMORY; }
    const BYTE* source = encoded.data() + 1024u;
    for (std::uint64_t i = 0u; i < pixelCount; ++i) {
        BYTE* target = pixels.data() + static_cast<std::size_t>(i) * 4u;
        target[0] = source[i * 3u + 2u];
        target[1] = source[i * 3u + 1u];
        target[2] = source[i * 3u + 0u];
        target[3] = 255u;
    }
    return RenderDecodedBgraThumbnail(width, height, pixels, requestedEdge, bitmap);
}

bool DecodeTgaPixel(const BYTE*& cursor, const BYTE* end, BYTE depth, bool grayscale,
                    BYTE* bgra) noexcept {
    const UINT bytesPerPixel = grayscale ? 1u : depth / 8u;
    if (bytesPerPixel == 0u || static_cast<std::size_t>(end - cursor) < bytesPerPixel) return false;
    if (grayscale) {
        bgra[0] = bgra[1] = bgra[2] = cursor[0];
        bgra[3] = 255u;
    } else {
        bgra[0] = cursor[0];
        bgra[1] = cursor[1];
        bgra[2] = cursor[2];
        bgra[3] = bytesPerPixel == 4u ? cursor[3] : 255u;
    }
    cursor += bytesPerPixel;
    return true;
}

HRESULT RenderTgaThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                           HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || !LooksLikeTga(encoded)) return WINCODEC_ERR_BADIMAGE;
    const BYTE idLength = encoded[0];
    const BYTE imageType = encoded[2];
    const UINT width = ReadLe16(encoded.data() + 12u);
    const UINT height = ReadLe16(encoded.data() + 14u);
    const BYTE depth = encoded[16];
    const BYTE descriptor = encoded[17];
    const bool grayscale = imageType == 3u || imageType == 11u;
    const bool rle = imageType == 10u || imageType == 11u;
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(width) * height;
    if (pixelCount == 0u || pixelCount > kMaximumExrPixels) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    std::size_t bytes = 0u;
    if (!CheckedBgraBytes(width, height, bytes)) return E_OUTOFMEMORY;
    std::vector<BYTE> pixels;
    try { pixels.assign(bytes, 0u); } catch (...) { return E_OUTOFMEMORY; }
    std::size_t offset = 18u + idLength;
    if (offset > encoded.size()) return WINCODEC_ERR_BADIMAGE;
    const BYTE* cursor = encoded.data() + offset;
    const BYTE* end = encoded.data() + encoded.size();
    const bool topOrigin = (descriptor & 0x20u) != 0u;
    const bool rightOrigin = (descriptor & 0x10u) != 0u;
    auto writePixel = [&](std::uint64_t logicalIndex, const BYTE* value) noexcept {
        const UINT sourceY = static_cast<UINT>(logicalIndex / width);
        const UINT sourceX = static_cast<UINT>(logicalIndex % width);
        const UINT x = rightOrigin ? width - 1u - sourceX : sourceX;
        const UINT y = topOrigin ? sourceY : height - 1u - sourceY;
        BYTE* target = pixels.data() +
            (static_cast<std::size_t>(y) * width + x) * 4u;
        std::memcpy(target, value, 4u);
    };
    std::uint64_t produced = 0u;
    while (produced < pixelCount) {
        if (!rle) {
            BYTE value[4]{};
            if (!DecodeTgaPixel(cursor, end, depth, grayscale, value)) return WINCODEC_ERR_BADIMAGE;
            writePixel(produced++, value);
            continue;
        }
        if (cursor >= end) return WINCODEC_ERR_BADIMAGE;
        const BYTE packet = *cursor++;
        const UINT count = (packet & 0x7fu) + 1u;
        if (count > pixelCount - produced) return WINCODEC_ERR_BADIMAGE;
        if ((packet & 0x80u) != 0u) {
            BYTE value[4]{};
            if (!DecodeTgaPixel(cursor, end, depth, grayscale, value)) return WINCODEC_ERR_BADIMAGE;
            for (UINT i = 0u; i < count; ++i) writePixel(produced++, value);
        } else {
            for (UINT i = 0u; i < count; ++i) {
                BYTE value[4]{};
                if (!DecodeTgaPixel(cursor, end, depth, grayscale, value)) return WINCODEC_ERR_BADIMAGE;
                writePixel(produced++, value);
            }
        }
    }
    return RenderDecodedBgraThumbnail(width, height, pixels, requestedEdge, bitmap);
}

bool DecodeIffByteRunRow(const BYTE*& cursor, const BYTE* end, BYTE* output,
                         std::size_t targetBytes) noexcept {
    std::size_t written = 0u;
    while (written < targetBytes) {
        if (cursor >= end) return false;
        const std::int8_t control = static_cast<std::int8_t>(*cursor++);
        if (control >= 0) {
            const std::size_t count = static_cast<std::size_t>(control) + 1u;
            if (count > targetBytes - written || static_cast<std::size_t>(end - cursor) < count) return false;
            std::memcpy(output + written, cursor, count);
            cursor += count;
            written += count;
        } else {
            const std::size_t count = static_cast<std::size_t>(1 - static_cast<int>(control));
            if (cursor >= end || count > targetBytes - written) return false;
            std::memset(output + written, *cursor++, count);
            written += count;
        }
    }
    return true;
}

HRESULT RenderIffThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                           HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || encoded.size() < 40u ||
        std::memcmp(encoded.data(), "FORM", 4u) != 0 ||
        std::memcmp(encoded.data() + 8u, "ILBM", 4u) != 0) {
        return WINCODEC_ERR_BADIMAGE;
    }
    const BYTE* bmhd = nullptr;
    std::size_t bmhdSize = 0u;
    const BYTE* body = nullptr;
    std::size_t bodySize = 0u;
    const BYTE* cmap = nullptr;
    std::size_t cmapSize = 0u;
    std::size_t offset = 12u;
    while (offset + 8u <= encoded.size()) {
        const BYTE* chunk = encoded.data() + offset;
        const std::uint32_t size = ReadBe32(chunk + 4u);
        const std::size_t dataOffset = offset + 8u;
        if (size > encoded.size() - dataOffset) return WINCODEC_ERR_BADIMAGE;
        if (std::memcmp(chunk, "BMHD", 4u) == 0) { bmhd = encoded.data() + dataOffset; bmhdSize = size; }
        else if (std::memcmp(chunk, "BODY", 4u) == 0) { body = encoded.data() + dataOffset; bodySize = size; }
        else if (std::memcmp(chunk, "CMAP", 4u) == 0) { cmap = encoded.data() + dataOffset; cmapSize = size; }
        const std::uint64_t next = static_cast<std::uint64_t>(dataOffset) + size + (size & 1u);
        if (next > encoded.size()) break;
        offset = static_cast<std::size_t>(next);
    }
    if (!bmhd || bmhdSize < 20u || !body) return WINCODEC_ERR_BADIMAGE;
    const UINT width = ReadBe16(bmhd + 0u);
    const UINT height = ReadBe16(bmhd + 2u);
    const BYTE planes = bmhd[8];
    const BYTE masking = bmhd[9];
    const BYTE compression = bmhd[10];
    const UINT transparentColor = ReadBe16(bmhd + 12u);
    if (width == 0u || height == 0u || (planes > 8u && planes != 24u) || planes == 0u || compression > 1u) {
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(width) * height;
    if (pixelCount == 0u || pixelCount > kMaximumExrPixels) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    const std::size_t rowBytes = ((static_cast<std::size_t>(width) + 15u) / 16u) * 2u;
    const UINT storedPlanes = static_cast<UINT>(planes) + (masking == 1u ? 1u : 0u);
    if (rowBytes == 0u || storedPlanes == 0u || rowBytes > SIZE_MAX / storedPlanes) return E_OUTOFMEMORY;
    std::vector<BYTE> planeRows;
    std::size_t outputBytes = 0u;
    if (!CheckedBgraBytes(width, height, outputBytes)) return E_OUTOFMEMORY;
    std::vector<BYTE> pixels;
    try {
        planeRows.resize(rowBytes * storedPlanes);
        pixels.resize(outputBytes);
    } catch (...) { return E_OUTOFMEMORY; }
    const BYTE* cursor = body;
    const BYTE* end = body + bodySize;
    for (UINT y = 0u; y < height; ++y) {
        for (UINT p = 0u; p < storedPlanes; ++p) {
            BYTE* row = planeRows.data() + static_cast<std::size_t>(p) * rowBytes;
            if (compression == 0u) {
                if (static_cast<std::size_t>(end - cursor) < rowBytes) return WINCODEC_ERR_BADIMAGE;
                std::memcpy(row, cursor, rowBytes);
                cursor += rowBytes;
            } else if (!DecodeIffByteRunRow(cursor, end, row, rowBytes)) {
                return WINCODEC_ERR_BADIMAGE;
            }
        }
        for (UINT x = 0u; x < width; ++x) {
            const BYTE bit = static_cast<BYTE>(1u << (7u - (x & 7u)));
            const std::size_t byteIndex = x >> 3u;
            BYTE r = 0u, g = 0u, b = 0u, a = 255u;
            if (planes == 24u) {
                for (UINT p = 0u; p < 8u; ++p) {
                    if (planeRows[static_cast<std::size_t>(p) * rowBytes + byteIndex] & bit) r |= static_cast<BYTE>(1u << p);
                    if (planeRows[static_cast<std::size_t>(p + 8u) * rowBytes + byteIndex] & bit) g |= static_cast<BYTE>(1u << p);
                    if (planeRows[static_cast<std::size_t>(p + 16u) * rowBytes + byteIndex] & bit) b |= static_cast<BYTE>(1u << p);
                }
            } else {
                UINT index = 0u;
                for (UINT p = 0u; p < planes; ++p) {
                    if (planeRows[static_cast<std::size_t>(p) * rowBytes + byteIndex] & bit) index |= 1u << p;
                }
                if (cmap && static_cast<std::uint64_t>(index) * 3ull + 2ull < cmapSize) {
                    r = cmap[index * 3u + 0u]; g = cmap[index * 3u + 1u]; b = cmap[index * 3u + 2u];
                } else {
                    const UINT maxIndex = (1u << planes) - 1u;
                    const BYTE gray = maxIndex ? static_cast<BYTE>((index * 255u + maxIndex / 2u) / maxIndex) : 0u;
                    r = g = b = gray;
                }
                if (masking == 2u && index == transparentColor) a = 0u;
            }
            if (masking == 1u) {
                const BYTE* maskRow = planeRows.data() + static_cast<std::size_t>(planes) * rowBytes;
                a = (maskRow[byteIndex] & bit) ? 255u : 0u;
            }
            BYTE* target = pixels.data() +
                (static_cast<std::size_t>(y) * width + x) * 4u;
            target[0] = b; target[1] = g; target[2] = r; target[3] = a;
        }
    }
    return RenderDecodedBgraThumbnail(width, height, pixels, requestedEdge, bitmap);
}

HRESULT RenderEpsThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                           HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || encoded.size() < 30u ||
        encoded[0] != 0xc5u || encoded[1] != 0xd0u ||
        encoded[2] != 0xd3u || encoded[3] != 0xc6u) {
        return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    }
    const std::uint32_t tiffOffset = ReadLe32(encoded.data() + 20u);
    const std::uint32_t tiffLength = ReadLe32(encoded.data() + 24u);
    if (tiffOffset == 0u || tiffLength < 8u || tiffOffset > encoded.size() ||
        tiffLength > encoded.size() - tiffOffset) {
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
    std::vector<BYTE> preview;
    try {
        preview.assign(encoded.begin() + tiffOffset, encoded.begin() + tiffOffset + tiffLength);
    } catch (...) { return E_OUTOFMEMORY; }
    if (IsTiffCmyk(preview)) return RenderCmykTiffThumbnail(preview, requestedEdge, bitmap);
    return RenderTiffThumbnail(preview, requestedEdge, bitmap);
}

float FinitePositive(float value) noexcept {
    return std::isfinite(value) && value > 0.0f ? value : 0.0f;
}

float LinearToSrgb(float value) noexcept;
BYTE ToByte(float value) noexcept;

struct RadianceHeader {
    UINT width = 0u;
    UINT height = 0u;
    bool flipX = false;
    bool flipY = false;
    std::size_t pixelOffset = 0u;
};

bool ReadRadianceLine(const std::vector<BYTE>& encoded, std::size_t& cursor,
                      std::string& line) noexcept {
    line.clear();
    if (cursor >= encoded.size()) return false;
    const std::size_t begin = cursor;
    while (cursor < encoded.size() && encoded[cursor] != '\n' && encoded[cursor] != '\r') ++cursor;
    try {
        line.assign(reinterpret_cast<const char*>(encoded.data() + begin), cursor - begin);
    } catch (...) {
        return false;
    }
    if (cursor < encoded.size() && encoded[cursor] == '\r') ++cursor;
    if (cursor < encoded.size() && encoded[cursor] == '\n') ++cursor;
    return true;
}

bool ParseRadianceHeader(const std::vector<BYTE>& encoded, RadianceHeader& header) noexcept {
    header = {};
    std::size_t cursor = 0u;
    std::string line;
    if (!ReadRadianceLine(encoded, cursor, line) ||
        (line != "#?RADIANCE" && line != "#?RGBE")) return false;
    bool rgbe = false;
    for (unsigned int lineCount = 0u; lineCount < 256u; ++lineCount) {
        if (!ReadRadianceLine(encoded, cursor, line)) return false;
        if (line.empty()) break;
        if (line == "FORMAT=32-bit_rle_rgbe") rgbe = true;
    }
    if (!rgbe || !ReadRadianceLine(encoded, cursor, line)) return false;
    char firstAxis[3]{};
    char secondAxis[3]{};
    int firstLength = 0;
    int secondLength = 0;
    if (sscanf_s(line.c_str(), "%2s %d %2s %d", firstAxis,
        static_cast<unsigned int>(sizeof(firstAxis)), &firstLength, secondAxis,
        static_cast<unsigned int>(sizeof(secondAxis)), &secondLength) != 4 ||
        firstLength <= 0 || secondLength <= 0 ||
        (firstAxis[1] != 'Y' && firstAxis[1] != 'y') ||
        (secondAxis[1] != 'X' && secondAxis[1] != 'x')) return false;
    const std::uint64_t pixels = static_cast<std::uint64_t>(firstLength) * secondLength;
    if (pixels == 0u || pixels > kMaximumExrPixels) return false;
    header.width = static_cast<UINT>(secondLength);
    header.height = static_cast<UINT>(firstLength);
    header.flipY = firstAxis[0] == '+';
    header.flipX = secondAxis[0] == '-';
    header.pixelOffset = cursor;
    return cursor < encoded.size();
}

bool DecodeRadianceScanline(const std::vector<BYTE>& encoded, std::size_t& cursor,
                            UINT width, std::vector<BYTE>& scanline) noexcept {
    if (width == 0u || cursor > encoded.size() ||
        static_cast<std::uint64_t>(width) * 4u > SIZE_MAX) return false;
    try { scanline.assign(static_cast<std::size_t>(width) * 4u, 0u); }
    catch (...) { return false; }
    const bool modern = width >= 8u && width <= 32767u && cursor + 4u <= encoded.size() &&
        encoded[cursor] == 2u && encoded[cursor + 1u] == 2u &&
        (encoded[cursor + 2u] & 0x80u) == 0u &&
        ((static_cast<UINT>(encoded[cursor + 2u]) << 8u) | encoded[cursor + 3u]) == width;
    if (!modern) {
        const std::size_t bytes = static_cast<std::size_t>(width) * 4u;
        if (bytes > encoded.size() - cursor) return false;
        std::memcpy(scanline.data(), encoded.data() + cursor, bytes);
        cursor += bytes;
        return true;
    }
    cursor += 4u;
    std::vector<BYTE> planar;
    try { planar.assign(static_cast<std::size_t>(width) * 4u, 0u); }
    catch (...) { return false; }
    for (UINT channel = 0u; channel < 4u; ++channel) {
        UINT x = 0u;
        while (x < width) {
            if (cursor >= encoded.size()) return false;
            const BYTE code = encoded[cursor++];
            if (code > 128u) {
                const UINT count = code - 128u;
                if (count == 0u || count > width - x || cursor >= encoded.size()) return false;
                const BYTE value = encoded[cursor++];
                std::fill_n(planar.data() + static_cast<std::size_t>(channel) * width + x,
                    count, value);
                x += count;
            } else {
                const UINT count = code;
                if (count == 0u || count > width - x || count > encoded.size() - cursor) return false;
                std::memcpy(planar.data() + static_cast<std::size_t>(channel) * width + x,
                    encoded.data() + cursor, count);
                cursor += count;
                x += count;
            }
        }
    }
    for (UINT x = 0u; x < width; ++x) {
        for (UINT channel = 0u; channel < 4u; ++channel) {
            scanline[static_cast<std::size_t>(x) * 4u + channel] =
                planar[static_cast<std::size_t>(channel) * width + x];
        }
    }
    return true;
}

void DecodeRgbe(const BYTE* pixel, float& red, float& green, float& blue) noexcept {
    red = green = blue = 0.0f;
    if (!pixel || pixel[3] == 0u) return;
    const float scale = std::ldexp(1.0f, static_cast<int>(pixel[3]) - (128 + 8));
    red = pixel[0] * scale;
    green = pixel[1] * scale;
    blue = pixel[2] * scale;
}

HRESULT RenderRadianceThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                                HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u) return E_INVALIDARG;
    *bitmap = nullptr;
    RadianceHeader header{};
    if (!ParseRadianceHeader(encoded, header)) return WINCODEC_ERR_BADIMAGE;
    std::size_t rgbeBytes = 0u;
    if (!CheckedBgraBytes(header.width, header.height, rgbeBytes)) return E_OUTOFMEMORY;
    std::vector<BYTE> rgbe;
    try { rgbe.assign(rgbeBytes, 0u); } catch (...) { return E_OUTOFMEMORY; }
    std::size_t cursor = header.pixelOffset;
    std::vector<BYTE> scanline;
    for (UINT sourceY = 0u; sourceY < header.height; ++sourceY) {
        if (!DecodeRadianceScanline(encoded, cursor, header.width, scanline)) {
            return WINCODEC_ERR_BADIMAGE;
        }
        const UINT targetY = header.flipY ? header.height - 1u - sourceY : sourceY;
        for (UINT sourceX = 0u; sourceX < header.width; ++sourceX) {
            const UINT targetX = header.flipX ? header.width - 1u - sourceX : sourceX;
            std::memcpy(rgbe.data() + (static_cast<std::size_t>(targetY) * header.width + targetX) * 4u,
                scanline.data() + static_cast<std::size_t>(sourceX) * 4u, 4u);
        }
    }
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(header.width) * header.height;
    const std::uint64_t sampleStep = std::max<std::uint64_t>(1u, pixelCount / 4096u);
    double logSum = 0.0;
    std::uint64_t samples = 0u;
    for (std::uint64_t index = 0u; index < pixelCount; index += sampleStep) {
        float red = 0.0f, green = 0.0f, blue = 0.0f;
        DecodeRgbe(rgbe.data() + index * 4u, red, green, blue);
        const float luminance = 0.2126f * red + 0.7152f * green + 0.0722f * blue;
        if (luminance > 1.0e-6f && std::isfinite(luminance)) {
            logSum += std::log(static_cast<double>(luminance));
            ++samples;
        }
    }
    float exposure = 1.0f;
    if (samples > 0u) {
        const double average = std::exp(logSum / static_cast<double>(samples));
        if (std::isfinite(average) && average > 1.0e-8) {
            exposure = static_cast<float>(std::clamp(0.18 / average, 0.05, 32.0));
        }
    }
    UINT outputWidth = 0u, outputHeight = 0u;
    ComputeOutputSize(header.width, header.height, requestedEdge, outputWidth, outputHeight);
    std::size_t outputBytes = 0u;
    if (!CheckedBgraBytes(outputWidth, outputHeight, outputBytes)) return E_OUTOFMEMORY;
    std::vector<BYTE> pixels;
    try { pixels.assign(outputBytes, 255u); } catch (...) { return E_OUTOFMEMORY; }
    for (UINT y = 0u; y < outputHeight; ++y) {
        const UINT sourceY = std::min(header.height - 1u,
            static_cast<UINT>((static_cast<std::uint64_t>(y) * header.height) / outputHeight));
        for (UINT x = 0u; x < outputWidth; ++x) {
            const UINT sourceX = std::min(header.width - 1u,
                static_cast<UINT>((static_cast<std::uint64_t>(x) * header.width) / outputWidth));
            float red = 0.0f, green = 0.0f, blue = 0.0f;
            DecodeRgbe(rgbe.data() + (static_cast<std::size_t>(sourceY) * header.width + sourceX) * 4u,
                red, green, blue);
            BYTE* target = pixels.data() + (static_cast<std::size_t>(y) * outputWidth + x) * 4u;
            target[2] = ToByte(LinearToSrgb(1.0f - std::exp(-FinitePositive(red) * exposure)));
            target[1] = ToByte(LinearToSrgb(1.0f - std::exp(-FinitePositive(green) * exposure)));
            target[0] = ToByte(LinearToSrgb(1.0f - std::exp(-FinitePositive(blue) * exposure)));
            target[3] = 255u;
        }
    }
    return CreateBitmap(pixels, outputWidth, outputHeight, bitmap);
}

float LinearToSrgb(float value) noexcept {
    value = std::clamp(value, 0.0f, 1.0f);
    if (value <= 0.0031308f) return value * 12.92f;
    return 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

BYTE ToByte(float value) noexcept {
    return static_cast<BYTE>(std::clamp(value * 255.0f + 0.5f, 0.0f, 255.0f));
}

std::uint32_t ReadLittleEndianU32(const BYTE* value) noexcept {
    return static_cast<std::uint32_t>(value[0]) |
        (static_cast<std::uint32_t>(value[1]) << 8u) |
        (static_cast<std::uint32_t>(value[2]) << 16u) |
        (static_cast<std::uint32_t>(value[3]) << 24u);
}

bool ReadExrHeaderString(const std::vector<BYTE>& encoded, std::size_t& offset,
                         std::string& value) noexcept {
    value.clear();
    if (offset >= encoded.size()) return false;
    const std::size_t begin = offset;
    while (offset < encoded.size() && encoded[offset] != 0u) ++offset;
    if (offset >= encoded.size() || offset - begin > 255u) return false;
    try {
        value.assign(reinterpret_cast<const char*>(encoded.data() + begin), offset - begin);
    } catch (...) {
        return false;
    }
    ++offset;
    return true;
}

HRESULT TryRenderExrEmbeddedPreview(const std::vector<BYTE>& encoded, UINT requestedEdge,
                                    HBITMAP* bitmap) noexcept {
    // OpenEXR may carry a standard 8-bit RGBA `preview` attribute in the file
    // header. Prefer it when available: it is already display-ready and lets
    // Explorer show a useful thumbnail even when the full image uses a codec
    // this compact provider does not decode.
    if (!bitmap || encoded.size() < 12u || requestedEdge == 0u) return E_INVALIDARG;
    *bitmap = nullptr;
    std::size_t offset = 8u;  // 4-byte magic + 4-byte version/flags.
    for (unsigned attributeIndex = 0u; attributeIndex < 1024u && offset < encoded.size();
         ++attributeIndex) {
        if (encoded[offset] == 0u) return S_FALSE;
        std::string name;
        std::string type;
        if (!ReadExrHeaderString(encoded, offset, name) ||
            !ReadExrHeaderString(encoded, offset, type) ||
            offset + 4u > encoded.size()) {
            return WINCODEC_ERR_BADIMAGE;
        }
        const std::uint32_t payloadSize = ReadLittleEndianU32(encoded.data() + offset);
        offset += 4u;
        if (payloadSize > encoded.size() - offset) return WINCODEC_ERR_BADIMAGE;
        if (name == "preview" && type == "preview") {
            if (payloadSize < 8u) return WINCODEC_ERR_BADIMAGE;
            const BYTE* payload = encoded.data() + offset;
            const std::uint32_t width = ReadLittleEndianU32(payload);
            const std::uint32_t height = ReadLittleEndianU32(payload + 4u);
            if (width == 0u || height == 0u) return WINCODEC_ERR_BADIMAGE;
            const std::uint64_t required = 8ull +
                static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ull;
            if (required > payloadSize || required > kMaximumRasterBytes) {
                return WINCODEC_ERR_BADIMAGE;
            }
            UINT outputWidth = 0u;
            UINT outputHeight = 0u;
            ComputeOutputSize(width, height, requestedEdge, outputWidth, outputHeight);
            std::size_t outputBytes = 0u;
            if (!CheckedBgraBytes(outputWidth, outputHeight, outputBytes)) return E_OUTOFMEMORY;
            std::vector<BYTE> pixels;
            try {
                pixels.resize(outputBytes);
            } catch (...) {
                return E_OUTOFMEMORY;
            }
            const BYTE* rgba = payload + 8u;
            auto sample = [&](int x, int y, int channel) noexcept -> float {
                x = std::clamp(x, 0, static_cast<int>(width) - 1);
                y = std::clamp(y, 0, static_cast<int>(height) - 1);
                return static_cast<float>(rgba[(static_cast<std::size_t>(y) * width +
                    static_cast<std::size_t>(x)) * 4u + static_cast<std::size_t>(channel)]);
            };
            for (UINT y = 0u; y < outputHeight; ++y) {
                const float sourceY = ((static_cast<float>(y) + 0.5f) * static_cast<float>(height) /
                    static_cast<float>(outputHeight)) - 0.5f;
                const int y0 = static_cast<int>(std::floor(sourceY));
                const int y1 = y0 + 1;
                const float fy = sourceY - static_cast<float>(y0);
                for (UINT x = 0u; x < outputWidth; ++x) {
                    const float sourceX = ((static_cast<float>(x) + 0.5f) * static_cast<float>(width) /
                        static_cast<float>(outputWidth)) - 0.5f;
                    const int x0 = static_cast<int>(std::floor(sourceX));
                    const int x1 = x0 + 1;
                    const float fx = sourceX - static_cast<float>(x0);
                    float rgbaSample[4]{};
                    for (int channel = 0; channel < 4; ++channel) {
                        const float top = sample(x0, y0, channel) * (1.0f - fx) +
                            sample(x1, y0, channel) * fx;
                        const float bottom = sample(x0, y1, channel) * (1.0f - fx) +
                            sample(x1, y1, channel) * fx;
                        rgbaSample[channel] = top * (1.0f - fy) + bottom * fy;
                    }
                    const float alpha = std::clamp(rgbaSample[3] / 255.0f, 0.0f, 1.0f);
                    BYTE* target = pixels.data() +
                        (static_cast<std::size_t>(y) * outputWidth + x) * 4u;
                    target[0] = ToByte((rgbaSample[2] / 255.0f) * alpha);
                    target[1] = ToByte((rgbaSample[1] / 255.0f) * alpha);
                    target[2] = ToByte((rgbaSample[0] / 255.0f) * alpha);
                    target[3] = ToByte(alpha);
                }
            }
            return CreateBitmap(pixels, outputWidth, outputHeight, bitmap);
        }
        offset += payloadSize;
    }
    return S_FALSE;
}

HRESULT RenderExrThumbnail(const std::vector<BYTE>& encoded, UINT requestedEdge,
                           HBITMAP* bitmap) noexcept {
    if (!bitmap || requestedEdge == 0u || encoded.empty()) return E_INVALIDARG;
    *bitmap = nullptr;

    const HRESULT previewHr = TryRenderExrEmbeddedPreview(encoded, requestedEdge, bitmap);
    if (previewHr == S_OK && *bitmap) return S_OK;
    if (FAILED(previewHr) && previewHr != WINCODEC_ERR_BADIMAGE) return previewHr;
    if (*bitmap) {
        DeleteObject(*bitmap);
        *bitmap = nullptr;
    }

    EXRVersion version{};
    if (ParseEXRVersionFromMemory(&version, encoded.data(), encoded.size()) != TINYEXR_SUCCESS) {
        return WINCODEC_ERR_BADIMAGE;
    }
    if (version.non_image || version.multipart) return WINCODEC_ERR_UNSUPPORTEDOPERATION;

    EXRHeader header{};
    InitEXRHeader(&header);
    const char* parseError = nullptr;
    const int headerResult = ParseEXRHeaderFromMemory(
        &header, &version, encoded.data(), encoded.size(), &parseError);
    if (headerResult != TINYEXR_SUCCESS) {
        if (parseError) FreeEXRErrorMessage(parseError);
        FreeEXRHeader(&header);
        return WINCODEC_ERR_BADIMAGE;
    }
    const std::int64_t width64 = static_cast<std::int64_t>(header.data_window.max_x) -
        static_cast<std::int64_t>(header.data_window.min_x) + 1ll;
    const std::int64_t height64 = static_cast<std::int64_t>(header.data_window.max_y) -
        static_cast<std::int64_t>(header.data_window.min_y) + 1ll;
    FreeEXRHeader(&header);
    if (width64 <= 0 || height64 <= 0 || width64 > UINT_MAX || height64 > UINT_MAX ||
        static_cast<std::uint64_t>(width64) * static_cast<std::uint64_t>(height64) > kMaximumExrPixels) {
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    float* rgba = nullptr;
    int width = 0;
    int height = 0;
    const char* loadError = nullptr;
    const int loadResult = LoadEXRFromMemory(
        &rgba, &width, &height, encoded.data(), encoded.size(), &loadError);
    if (loadResult != TINYEXR_SUCCESS || !rgba || width <= 0 || height <= 0) {
        if (loadError) FreeEXRErrorMessage(loadError);
        std::free(rgba);
        return WINCODEC_ERR_BADIMAGE;
    }
    if (loadError) FreeEXRErrorMessage(loadError);

    const std::uint64_t pixelCount = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
    if (pixelCount == 0u || pixelCount > kMaximumExrPixels) {
        std::free(rgba);
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    // EXR is usually scene-linear HDR. Estimate one exposure from a sparse
    // luminance sample, then use a smooth highlight rolloff and the sRGB transfer
    // curve. This gives Explorer a stable SDR thumbnail without clipping every
    // value above 1.0 to white.
    const std::uint64_t sampleStep = std::max<std::uint64_t>(1u, pixelCount / 4096u);
    double logLuminanceSum = 0.0;
    std::uint64_t luminanceSamples = 0u;
    for (std::uint64_t i = 0u; i < pixelCount; i += sampleStep) {
        const float r = FinitePositive(rgba[i * 4u + 0u]);
        const float g = FinitePositive(rgba[i * 4u + 1u]);
        const float b = FinitePositive(rgba[i * 4u + 2u]);
        const float luminance = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        if (luminance > 1.0e-6f) {
            logLuminanceSum += std::log(static_cast<double>(luminance));
            ++luminanceSamples;
        }
    }
    float exposure = 1.0f;
    if (luminanceSamples > 0u) {
        const double logAverage = std::exp(logLuminanceSum / static_cast<double>(luminanceSamples));
        if (std::isfinite(logAverage) && logAverage > 1.0e-8) {
            exposure = static_cast<float>(std::clamp(0.18 / logAverage, 0.05, 32.0));
        }
    }

    UINT outputWidth = 0u;
    UINT outputHeight = 0u;
    ComputeOutputSize(static_cast<UINT>(width), static_cast<UINT>(height), requestedEdge,
                      outputWidth, outputHeight);
    std::size_t outputBytes = 0u;
    if (!CheckedBgraBytes(outputWidth, outputHeight, outputBytes)) {
        std::free(rgba);
        return E_OUTOFMEMORY;
    }
    std::vector<BYTE> pixels;
    try {
        pixels.resize(outputBytes);
    } catch (...) {
        std::free(rgba);
        return E_OUTOFMEMORY;
    }

    auto sample = [&](int x, int y, int channel) noexcept -> float {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                     static_cast<std::size_t>(x)) * 4u + static_cast<std::size_t>(channel)];
    };
    for (UINT y = 0u; y < outputHeight; ++y) {
        const float sourceY = ((static_cast<float>(y) + 0.5f) * static_cast<float>(height) /
            static_cast<float>(outputHeight)) - 0.5f;
        const int y0 = static_cast<int>(std::floor(sourceY));
        const int y1 = y0 + 1;
        const float fy = sourceY - static_cast<float>(y0);
        for (UINT x = 0u; x < outputWidth; ++x) {
            const float sourceX = ((static_cast<float>(x) + 0.5f) * static_cast<float>(width) /
                static_cast<float>(outputWidth)) - 0.5f;
            const int x0 = static_cast<int>(std::floor(sourceX));
            const int x1 = x0 + 1;
            const float fx = sourceX - static_cast<float>(x0);
            float rgbaSample[4]{};
            for (int channel = 0; channel < 4; ++channel) {
                const float top = sample(x0, y0, channel) * (1.0f - fx) + sample(x1, y0, channel) * fx;
                const float bottom = sample(x0, y1, channel) * (1.0f - fx) + sample(x1, y1, channel) * fx;
                rgbaSample[channel] = top * (1.0f - fy) + bottom * fy;
            }
            const float alpha = std::clamp(std::isfinite(rgbaSample[3]) ? rgbaSample[3] : 1.0f, 0.0f, 1.0f);
            float display[3]{};
            for (int channel = 0; channel < 3; ++channel) {
                const float linear = FinitePositive(rgbaSample[channel]) * exposure;
                const float mapped = 1.0f - std::exp(-linear);
                display[channel] = LinearToSrgb(mapped) * alpha;
            }
            BYTE* target = pixels.data() +
                (static_cast<std::size_t>(y) * outputWidth + x) * 4u;
            target[0] = ToByte(display[2]);
            target[1] = ToByte(display[1]);
            target[2] = ToByte(display[0]);
            target[3] = ToByte(alpha);
        }
    }
    std::free(rgba);
    return CreateBitmap(pixels, outputWidth, outputHeight, bitmap);
}

std::wstring ModulePath() noexcept {
    wchar_t path[32768]{};
    const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase),
                                            path, static_cast<DWORD>(std::size(path)));
    if (length == 0u || length >= std::size(path)) return {};
    return std::wstring(path, length);
}

HRESULT SetStringValue(HKEY root, const wchar_t* subkey, const wchar_t* name,
                       const std::wstring& value) noexcept {
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(root, subkey, 0u, nullptr, 0u,
                                            KEY_SET_VALUE, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return HRESULT_FROM_WIN32(created);
    const DWORD bytes = static_cast<DWORD>((value.size() + 1u) * sizeof(wchar_t));
    const LSTATUS written = RegSetValueExW(key, name, 0u, REG_SZ,
                                          reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return written == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(written);
}

HRESULT DeleteStringValueIfOwned(HKEY root, const wchar_t* subkey, const wchar_t* name,
                                 const std::wstring& expected,
                                 bool* matched = nullptr, bool removeValue = true) noexcept {
    if (matched) *matched = false;
    if (expected.empty()) return S_OK;
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, subkey, 0u,
        KEY_QUERY_VALUE | KEY_SET_VALUE, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return S_OK;
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);

    DWORD type = 0u;
    DWORD bytes = 0u;
    LSTATUS status = RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes);
    if (status == ERROR_FILE_NOT_FOUND) {
        RegCloseKey(key);
        return S_OK;
    }
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        bytes == 0u || bytes % sizeof(wchar_t) != 0u) {
        RegCloseKey(key);
        return status == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(status);
    }
    std::vector<wchar_t> value(bytes / sizeof(wchar_t), L'\0');
    status = RegQueryValueExW(key, name, nullptr, &type,
        reinterpret_cast<LPBYTE>(value.data()), &bytes);
    if (status != ERROR_SUCCESS) {
        RegCloseKey(key);
        return HRESULT_FROM_WIN32(status);
    }
    if (value.empty() || value.back() != L'\0' ||
        _wcsicmp(value.data(), expected.c_str()) != 0) {
        RegCloseKey(key);
        return S_OK;
    }

    if (matched) *matched = true;
    if (!removeValue) {
        RegCloseKey(key);
        return S_OK;
    }

    const LSTATUS deleted = RegDeleteValueW(key, name);
    RegCloseKey(key);
    if (deleted == ERROR_SUCCESS || deleted == ERROR_FILE_NOT_FOUND) return S_OK;
    return HRESULT_FROM_WIN32(deleted);
}

HRESULT RegisterClass() noexcept {
    const std::wstring path = ModulePath();
    if (path.empty()) return HRESULT_FROM_WIN32(GetLastError());
    HRESULT hr = SetStringValue(HKEY_CURRENT_USER, kClassKey, nullptr,
                                L"Qiewer Color Managed Raster Thumbnail Provider");
    if (FAILED(hr)) return hr;
    const std::wstring inproc = std::wstring(kClassKey) + L"\\InprocServer32";
    hr = SetStringValue(HKEY_CURRENT_USER, inproc.c_str(), nullptr, path);
    if (FAILED(hr)) return hr;
    hr = SetStringValue(HKEY_CURRENT_USER, inproc.c_str(), L"ThreadingModel", L"Apartment");
    if (FAILED(hr)) return hr;
    return SetStringValue(HKEY_CURRENT_USER, kClassKey, L"Version", kVersion);
}

HRESULT UnregisterClass() noexcept {
    const std::wstring modulePath = ModulePath();
    if (modulePath.empty()) return S_OK;
    const std::wstring inproc = std::wstring(kClassKey) + L"\\InprocServer32";
    bool moduleOwned = false;
    HRESULT current = DeleteStringValueIfOwned(HKEY_CURRENT_USER, inproc.c_str(), nullptr,
        modulePath, &moduleOwned, false);
    if (FAILED(current) || !moduleOwned) return current;

    HRESULT result = DeleteStringValueIfOwned(HKEY_CURRENT_USER, kClassKey, nullptr,
        L"Qiewer Color Managed Raster Thumbnail Provider");
    current = DeleteStringValueIfOwned(HKEY_CURRENT_USER, inproc.c_str(), L"ThreadingModel",
        L"Apartment");
    if (SUCCEEDED(result) && FAILED(current)) result = current;
    current = DeleteStringValueIfOwned(HKEY_CURRENT_USER, kClassKey, L"Version", kVersion);
    if (SUCCEEDED(result) && FAILED(current)) result = current;
    if (FAILED(result)) return result;
    // Keep the module default as the final known Qiewer field removed.
    current = DeleteStringValueIfOwned(HKEY_CURRENT_USER, inproc.c_str(), nullptr,
        modulePath);
    if (SUCCEEDED(result) && FAILED(current)) result = current;
    return result;
}

class Provider final : public IThumbnailProvider, public IInitializeWithStream, public IInitializeWithFile {
public:
    Provider() noexcept { ++gObjectCount; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IThumbnailProvider) {
            *object = static_cast<IThumbnailProvider*>(this);
        } else if (iid == IID_IInitializeWithStream) {
            *object = static_cast<IInitializeWithStream*>(this);
        } else if (iid == IID_IInitializeWithFile) {
            *object = static_cast<IInitializeWithFile*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const ULONG value = --references_;
        if (value == 0u) delete this;
        return value;
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR pszFilePath, DWORD) noexcept override {
        if (!pszFilePath || !*pszFilePath) return E_INVALIDARG;
        if (stream_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        const wchar_t* ext = PathFindExtensionW(pszFilePath);
        if (ext && *ext) {
            if (*ext == L'.') ++ext;
            formatLabel_ = ext;
            if (!formatLabel_.empty()) CharUpperBuffW(formatLabel_.data(), static_cast<DWORD>(formatLabel_.size()));
        }
        IStream* fileStream = nullptr;
        HRESULT hr = SHCreateStreamOnFileEx(pszFilePath, STGM_READ | STGM_SHARE_DENY_NONE,
            FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &fileStream);
        if (FAILED(hr)) return hr;
        stream_ = fileStream;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Initialize(IStream* stream, DWORD) noexcept override {
        if (!stream) return E_INVALIDARG;
        if (stream_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        formatLabel_ = RasterStreamExtensionLabel(stream);
        stream_ = stream;
        stream_->AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetThumbnail(UINT cx, HBITMAP* bitmap,
                                           WTS_ALPHATYPE* alphaType) noexcept override {
        if (!bitmap || !alphaType) return E_POINTER;
        *bitmap = nullptr;
        *alphaType = WTSAT_RGB;
        if (!stream_ || cx == 0u) return E_INVALIDARG;
        try {
            // Classify from a tiny prefix first. Ordinary JPEG/TIFF files are
            // delegated to Windows using the original stream and are never
            // copied into a 512 MB in-memory buffer merely to make a thumbnail.
            std::vector<BYTE> prefix;
            HRESULT hr = ReadStreamPrefix(stream_, 32768u, prefix);
            if (FAILED(hr)) return hr;
            const RasterKind kind = DetectRasterKind(prefix);
            const std::wstring badgeLabel = RequestedRasterBadgeLabel(formatLabel_, kind);
            if (kind == RasterKind::Gif) {
                hr = RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);
                return AddRequestedRasterBadge(hr, bitmap, badgeLabel);
            }
            if (kind == RasterKind::Jpeg) {
                bool cmyk = false;
                const bool classificationKnown = IsJpegCmykStream(stream_, cmyk);
                if (!classificationKnown || !cmyk) {
                    hr = RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);
                    if (SUCCEEDED(hr)) return hr;
                }
                std::vector<BYTE> encoded;
                hr = ReadWholeStream(stream_, encoded);
                if (FAILED(hr)) return hr;
                return RenderJpegThumbnail(encoded, cx, bitmap);
            }
            if (kind == RasterKind::Tiff) {
                // Only CMYK/Separated TIFF is rendered by Qiewer. Ordinary RGB,
                // grayscale and palette TIFF remain on Microsoft's native Photo
                // Thumbnail Provider. This keeps normal TIFF behavior unchanged
                // while fixing the CMYK path that Windows commonly leaves blank.
                bool cmyk = false;
                const bool classificationKnown = IsTiffCmykStream(stream_, cmyk);
                if (!classificationKnown || !cmyk) {
                    if (badgeLabel.empty()) {
                        return RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);
                    }
                    hr = RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);
                    return AddRequestedRasterBadge(hr, bitmap, badgeLabel);
                }
                if (badgeLabel.empty()) {
                    return RenderCmykTiffThumbnail(stream_, cx, bitmap);
                }
                hr = RenderCmykTiffThumbnail(stream_, cx, bitmap);
                return AddRequestedRasterBadge(hr, bitmap, badgeLabel);
            }
            if (kind == RasterKind::Png || kind == RasterKind::Bmp ||
                kind == RasterKind::Heic || kind == RasterKind::Avif ||
                kind == RasterKind::Jxr || kind == RasterKind::Webp ||
                kind == RasterKind::Ico || kind == RasterKind::Cr2 ||
                kind == RasterKind::Cr3 || kind == RasterKind::Raf ||
                kind == RasterKind::Orf || kind == RasterKind::Rw2 ||
                kind == RasterKind::Nef || kind == RasterKind::Arw ||
                kind == RasterKind::Dng || kind == RasterKind::Pef ||
                kind == RasterKind::ThreeFr || kind == RasterKind::Iiq ||
                kind == RasterKind::Rwl) {
                hr = RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);
                return AddRequestedRasterBadge(hr, bitmap, badgeLabel);
            }
            if (kind == RasterKind::Unknown) {
                hr = RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);
                return AddRequestedRasterBadge(hr, bitmap, badgeLabel);
            }

            std::vector<BYTE> encoded;
            hr = ReadWholeStream(stream_, encoded);
            if (FAILED(hr)) return hr;
            switch (kind) {
                case RasterKind::Exr: {
                    *alphaType = WTSAT_ARGB;
                    hr = RenderExrThumbnail(encoded, cx, bitmap);
                    // Very large EXRs can exceed the compact in-process TinyEXR
                    // pixel budget. Preserve any installed Windows codec as a
                    // bounded fallback, then apply the same Qiewer badge.
                    if (FAILED(hr) || !*bitmap) {
                        if (*bitmap) {
                            DeleteObject(*bitmap);
                            *bitmap = nullptr;
                        }
                        hr = RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);
                    }
                    return AddRequestedRasterBadge(hr, bitmap, badgeLabel);
                }
                case RasterKind::RadianceHdr:
                    *alphaType = WTSAT_RGB;
                    return AddRequestedRasterBadge(
                        RenderRadianceThumbnail(encoded, cx, bitmap), bitmap, badgeLabel);
                case RasterKind::Tga:
                    *alphaType = WTSAT_ARGB;
                    return RenderTgaThumbnail(encoded, cx, bitmap);
                case RasterKind::Pxr:
                    return RenderPxrThumbnail(encoded, cx, bitmap);
                case RasterKind::Iff:
                    *alphaType = WTSAT_ARGB;
                    return RenderIffThumbnail(encoded, cx, bitmap);
                case RasterKind::Eps:
                    *alphaType = WTSAT_ARGB;
                    return RenderEpsThumbnail(encoded, cx, bitmap);
                case RasterKind::Svg:
                    *alphaType = WTSAT_ARGB;
                    return AddRequestedRasterBadge(
                        RenderSvgThumbnail(encoded, cx, bitmap), bitmap, badgeLabel);
                default:
                    return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
            }
        } catch (const std::bad_alloc&) {
            if (*bitmap) {
                DeleteObject(*bitmap);
                *bitmap = nullptr;
            }
            return E_OUTOFMEMORY;
        } catch (...) {
            if (*bitmap) {
                DeleteObject(*bitmap);
                *bitmap = nullptr;
            }
            return E_UNEXPECTED;
        }
    }

private:
    ~Provider() {
        SafeRelease(stream_);
        --gObjectCount;
    }

    std::atomic<ULONG> references_{1u};
    IStream* stream_ = nullptr;
    std::wstring formatLabel_;
};

class ClassFactory final : public IClassFactory {
public:
    ClassFactory() noexcept { ++gObjectCount; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid != IID_IUnknown && iid != IID_IClassFactory) return E_NOINTERFACE;
        *object = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const ULONG value = --references_;
        if (value == 0u) delete this;
        return value;
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid,
                                             void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        Provider* provider = new (std::nothrow) Provider();
        if (!provider) return E_OUTOFMEMORY;
        const HRESULT hr = provider->QueryInterface(iid, object);
        provider->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) noexcept override {
        if (lock) {
            ++gServerLocks;
            return S_OK;
        }
        ULONG current = gServerLocks.load();
        while (current != 0u) {
            if (gServerLocks.compare_exchange_weak(current, current - 1u)) return S_OK;
        }
        return E_UNEXPECTED;
    }

private:
    ~ClassFactory() { --gObjectCount; }
    std::atomic<ULONG> references_{1u};
};

}  // namespace

extern "C" HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID clsid, REFIID iid,
                                                     void** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != kClsid) return CLASS_E_CLASSNOTAVAILABLE;
    ClassFactory* factory = new (std::nothrow) ClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(iid, object);
    factory->Release();
    return hr;
}

extern "C" HRESULT STDAPICALLTYPE DllCanUnloadNow() {
    return gObjectCount.load() == 0u && gServerLocks.load() == 0u ? S_OK : S_FALSE;
}

extern "C" HRESULT STDAPICALLTYPE DllRegisterServer() {
    return RegisterClass();
}

extern "C" HRESULT STDAPICALLTYPE DllUnregisterServer() {
    return UnregisterClass();
}

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) noexcept {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
    return TRUE;
}
