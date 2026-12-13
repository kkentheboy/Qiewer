#include "thumbnail_registration.h"
#include "thumbnail_handler_state.h"
#include "thumbnail_provider_versions.h"
#include "thumbnail_badge_policy.h"

#include <objbase.h>
#include <exdisp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlguid.h>
#include <servprov.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace fasticc {
namespace {

constexpr wchar_t kThumbnailClsid[] = L"{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}";
constexpr wchar_t kThumbnailClsidKey[] = L"Software\\Classes\\CLSID\\{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}";
constexpr wchar_t kRasterThumbnailClsid[] = L"{754A66FE-D13E-445B-BA7E-579086FF282B}";
constexpr wchar_t kRasterThumbnailClsidKey[] = L"Software\\Classes\\CLSID\\{754A66FE-D13E-445B-BA7E-579086FF282B}";
constexpr wchar_t kThumbnailHandlerId[] = L"{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kLegacyWindowsPhotoThumbnailClsid[] = L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}";
constexpr wchar_t kQiewerImageProgIdThumbnailKey[] =
    L"Qiewer.Image\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kUserQiewerImageProgIdThumbnailKey[] =
    L"Software\\Classes\\Qiewer.Image\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kUserQiewerPsdProgIdThumbnailKey[] =
    L"Software\\Classes\\Qiewer.PSD\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kUserQiewerAiProgIdThumbnailKey[] =
    L"Software\\Classes\\Qiewer.AI\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kUserQiewerPdfProgIdThumbnailKey[] =
    L"Software\\Classes\\Qiewer.PDF\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kUserQiewerExrProgIdThumbnailKey[] =
    L"Software\\Classes\\Qiewer.EXR\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kUserQiewerHdrProgIdThumbnailKey[] =
    L"Software\\Classes\\Qiewer.HDR\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kUserQiewerPicProgIdThumbnailKey[] =
    L"Software\\Classes\\Qiewer.PIC\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr std::array<const wchar_t*, 5> kUserQiewerProgIdsWithLegacyTypeOverlay = {
    L"Software\\Classes\\Qiewer.AI",
    L"Software\\Classes\\Qiewer.PDF",
    L"Software\\Classes\\Qiewer.EXR",
    L"Software\\Classes\\Qiewer.HDR",
    L"Software\\Classes\\Qiewer.PIC"};
constexpr const wchar_t* kThumbnailVersion = thumbnail_versions::kShellProvider;
constexpr const wchar_t* kRasterThumbnailVersion = thumbnail_versions::kRasterProvider;
constexpr wchar_t kProviderDllName[] = L"QiewerThumbnail.dll";
constexpr wchar_t kRasterProviderDllName[] = L"QiewerCmykThumbnail.dll";
constexpr wchar_t kShellExRoot[] = L"Software\\Classes\\SystemFileAssociations\\";
constexpr std::array<const wchar_t*, 4> kExtensions = {L".psd", L".psb", L".ai", L".pdf"};
constexpr std::array<const wchar_t*, kManagedThumbnailBindingCount> kManagedExtensions = {
    L".psd", L".psb", L".ai", L".pdf", L".exr", L".tga", L".pxr", L".iff", L".eps", L".svg",
    L".hdr", L".pic", L".jpg", L".jpeg", L".jpe", L".jfif", L".tif", L".tiff", L".gif"};

// Every extension Qiewer can explicitly open/browse must have a Qiewer-owned
// Thumbnail Handler route, independently of the Windows default application.
// Generic raster formats are served by QiewerCmykThumbnail, which delegates
// ordinary WIC/Windows-codec formats when no Qiewer-specialized decoder is
// needed. Standalone PDF/AI/PSD and 3D models use QiewerThumbnail.
constexpr std::array<const wchar_t*, 64> kAllSupportedThumbnailExtensions = {
    L".psd", L".psb", L".ai", L".pdf",
    L".exr", L".tga", L".svg", L".hdr", L".pic",
    L".jpg", L".jpeg", L".jpe", L".jfif", L".tif", L".tiff", L".gif",
    L".png", L".bmp", L".dib", L".rle", L".wdp", L".jxr", L".hdp", L".ico",
    L".webp", L".heic", L".heif", L".avif", L".dds",
    L".3fr", L".ari", L".arw", L".bay", L".cr2", L".cr3", L".crw", L".dcr",
    L".dng", L".erf", L".fff", L".gpr", L".iiq", L".k25", L".kdc", L".mef",
    L".mos", L".mrw", L".nef", L".nrw", L".orf", L".pef", L".raf", L".raw",
    L".rw2", L".rwl", L".sr2", L".srf", L".srw", L".x3f",
    L".fbx", L".obj", L".stl", L".glb", L".gltf"};

// Older builds also claimed these legacy raster extensions even though the
// current Qiewer browse policy does not open them. Never retake them again,
// but restore any takeover state left by an upgrade/uninstall.
constexpr std::array<const wchar_t*, 3> kRetiredThumbnailExtensions = {
    L".pxr", L".iff", L".eps"};

constexpr CLSID kThumbnailClsidValue = {
    0xACC2EEBE, 0x219F, 0x4BD4,
    {0x87, 0x1C, 0xB2, 0xF5, 0x7A, 0xEB, 0x2B, 0x61}};

using RegisterFunction = HRESULT(STDAPICALLTYPE*)();

void AppendBigEndian16(std::vector<BYTE>& output, std::uint16_t value) {
    output.push_back(static_cast<BYTE>(value >> 8u));
    output.push_back(static_cast<BYTE>(value));
}

void AppendBigEndian32(std::vector<BYTE>& output, std::uint32_t value) {
    output.push_back(static_cast<BYTE>(value >> 24u));
    output.push_back(static_cast<BYTE>(value >> 16u));
    output.push_back(static_cast<BYTE>(value >> 8u));
    output.push_back(static_cast<BYTE>(value));
}

std::vector<BYTE> BuildProviderSelfTestJpeg() {
    std::vector<BYTE> output;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, 1u);
    if (!memory) return output;
    IStream* stream = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    do {
        if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream)) || !stream) {
            GlobalFree(memory);
            memory = nullptr;
            break;
        }
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) || !factory ||
            FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
            !encoder || FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) ||
            FAILED(encoder->CreateNewFrame(&frame, nullptr)) || !frame ||
            FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(8u, 8u))) break;
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        if (FAILED(frame->SetPixelFormat(&format)) ||
            !IsEqualGUID(format, GUID_WICPixelFormat24bppBGR)) break;
        std::array<BYTE, 8u * 8u * 3u> pixels{};
        for (std::size_t index = 0; index < pixels.size(); index += 3u) {
            pixels[index] = 32u;
            pixels[index + 1u] = 96u;
            pixels[index + 2u] = 224u;
        }
        if (FAILED(frame->WritePixels(8u, 8u * 3u, static_cast<UINT>(pixels.size()), pixels.data())) ||
            FAILED(frame->Commit()) || FAILED(encoder->Commit())) break;
        LARGE_INTEGER origin{};
        if (FAILED(stream->Seek(origin, STREAM_SEEK_SET, nullptr))) break;
        STATSTG stat{};
        if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.HighPart != 0 ||
            stat.cbSize.LowPart == 0) break;
        output.resize(stat.cbSize.LowPart);
        ULONG read = 0;
        if (FAILED(stream->Read(output.data(), static_cast<ULONG>(output.size()), &read)) ||
            read != output.size()) output.clear();
    } while (false);
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (factory) factory->Release();
    if (stream) stream->Release();
    else if (memory) GlobalFree(memory);
    return output;
}


std::string Base64Encode(const std::vector<BYTE>& input) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    if (input.empty()) return output;
    output.reserve(((input.size() + 2u) / 3u) * 4u);
    for (std::size_t index = 0; index < input.size(); index += 3u) {
        const std::uint32_t a = input[index];
        const std::uint32_t b = index + 1u < input.size() ? input[index + 1u] : 0u;
        const std::uint32_t c = index + 2u < input.size() ? input[index + 2u] : 0u;
        const std::uint32_t block = (a << 16u) | (b << 8u) | c;
        output.push_back(alphabet[(block >> 18u) & 63u]);
        output.push_back(alphabet[(block >> 12u) & 63u]);
        output.push_back(index + 1u < input.size() ? alphabet[(block >> 6u) & 63u] : '=');
        output.push_back(index + 2u < input.size() ? alphabet[block & 63u] : '=');
    }
    return output;
}

std::vector<BYTE> BuildProviderSelfTestAiXmp() {
    const std::vector<BYTE> jpeg = BuildProviderSelfTestJpeg();
    if (jpeg.empty()) return {};
    const std::string base64 = Base64Encode(jpeg);
    std::string payload = "%PDF-1.4\n%%Creator: Adobe Illustrator\n";
    payload += "<x:xmpmeta><rdf:RDF><rdf:Description><xmp:Thumbnails><rdf:Alt>";
    payload += "<rdf:li><xmpGImg:width>256</xmpGImg:width><xmpGImg:height>256</xmpGImg:height>";
    payload += "<xmpGImg:format>JPEG</xmpGImg:format><xmpGImg:image>";
    for (std::size_t index = 0; index < base64.size(); ++index) {
        payload.push_back(base64[index]);
        if ((index + 1u) % 64u == 0u) payload += "&#xA;";
    }
    payload += "</xmpGImg:image></rdf:li></rdf:Alt></xmp:Thumbnails>";
    payload += "</rdf:Description></rdf:RDF></x:xmpmeta>\n%%EOF\n";
    return std::vector<BYTE>(payload.begin(), payload.end());
}

std::vector<BYTE> BuildProviderSelfTestPsd(
    std::uint16_t resourceId = 1036u, bool includeEmbeddedThumbnail = true) {
    constexpr std::uint32_t width = 8u;
    constexpr std::uint32_t height = 8u;
    constexpr std::uint16_t channels = 3u;
    std::vector<BYTE> output;
    const std::vector<BYTE> jpeg = includeEmbeddedThumbnail
        ? BuildProviderSelfTestJpeg() : std::vector<BYTE>{};
    const std::size_t payloadSize = 28u + jpeg.size();
    const std::size_t resourceSize = jpeg.empty() ? 0u : 12u + payloadSize + (payloadSize & 1u);
    output.reserve(42u + resourceSize + static_cast<std::size_t>(width) * height * channels);
    output.insert(output.end(), {'8', 'B', 'P', 'S'});
    AppendBigEndian16(output, 1u);
    output.insert(output.end(), 6u, 0u);
    AppendBigEndian16(output, channels);
    AppendBigEndian32(output, height);
    AppendBigEndian32(output, width);
    AppendBigEndian16(output, 8u);
    AppendBigEndian16(output, 3u);
    AppendBigEndian32(output, 0u);
    AppendBigEndian32(output, static_cast<std::uint32_t>(resourceSize));
    if (!jpeg.empty()) {
        output.insert(output.end(), {'8', 'B', 'I', 'M'});
        AppendBigEndian16(output, resourceId);
        output.insert(output.end(), 2u, 0u);
        AppendBigEndian32(output, static_cast<std::uint32_t>(payloadSize));
        AppendBigEndian32(output, 1u);
        AppendBigEndian32(output, width);
        AppendBigEndian32(output, height);
        AppendBigEndian32(output, width * 3u);
        AppendBigEndian32(output, width * height * 3u);
        AppendBigEndian32(output, static_cast<std::uint32_t>(jpeg.size()));
        AppendBigEndian16(output, 24u);
        AppendBigEndian16(output, 1u);
        output.insert(output.end(), jpeg.begin(), jpeg.end());
        if (payloadSize & 1u) output.push_back(0u);
    }
    AppendBigEndian32(output, 0u);
    AppendBigEndian16(output, 0u);
    for (std::uint16_t channel = 0; channel < channels; ++channel) {
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                output.push_back(static_cast<BYTE>((channel * 67u + x * 23u + y * 11u) & 255u));
            }
        }
    }
    return output;
}


std::vector<BYTE> BuildProviderSelfTestAi() {
    std::vector<BYTE> pdf;
    const auto append = [&](const std::string& text) {
        pdf.insert(pdf.end(), text.begin(), text.end());
    };
    append("%PDF-1.4\n");
    std::array<std::size_t, 6u> offsets{};
    offsets[1] = pdf.size();
    append("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offsets[2] = pdf.size();
    // MediaBox is inherited from /Pages while Illustrator has written a bogus
    // 3x3 indirect ArtBox. TrimBox is the real 2:1 artboard. This mirrors the
    // supplied qiwer_logo2.ai failure mode instead of only testing ideal metadata.
    append("2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 160 80] >>\nendobj\n");
    offsets[3] = pdf.size();
    append("3 0 obj\n<< /Type /Page /Parent 2 0 R /ArtBox 5 0 R /TrimBox [0 0 160 80] /Resources << >> /Contents 4 0 R >>\nendobj\n");
    const std::string content = "0.95 0.55 0.08 rg\n20 10 120 60 re f\n";
    offsets[4] = pdf.size();
    append("4 0 obj\n<< /Length " + std::to_string(content.size()) + " >>\nstream\n");
    append(content);
    append("endstream\nendobj\n");
    offsets[5] = pdf.size();
    append("5 0 obj\n[0 0 3 3]\nendobj\n");
    const std::size_t xrefOffset = pdf.size();
    append("xref\n0 6\n0000000000 65535 f \n");
    for (std::size_t object = 1u; object <= 5u; ++object) {
        char line[32]{};
        std::snprintf(line, sizeof(line), "%010llu 00000 n \n",
            static_cast<unsigned long long>(offsets[object]));
        append(line);
    }
    append("trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n" +
        std::to_string(xrefOffset) + "\n%%EOF\n");

    // Keep the PDF marker deliberately beyond 4 KiB so the self-check catches
    // regressions where AI detection only scans the file header. The provider must
    // locate the marker and render the extracted PDF page, not an editor viewport.
    std::vector<BYTE> output;
    const std::string prefix = "%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator\n";
    output.insert(output.end(), prefix.begin(), prefix.end());
    output.resize(6144u, static_cast<BYTE>(' '));
    output.insert(output.end(), pdf.begin(), pdf.end());
    return output;
}

bool RunProviderSelfCheck(const std::wstring& dllPath) {
    if (dllPath.empty() || GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = apartment == S_OK || apartment == S_FALSE;
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;

    const auto runCase = [&](const std::vector<BYTE>& bytes, bool expectWideArtboard = false) -> bool {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
        IStream* stream = nullptr;
        IThumbnailProvider* provider = nullptr;
        IInitializeWithStream* initializer = nullptr;
        HBITMAP bitmap = nullptr;
        bool healthy = true;
        if (!memory) return false;
        void* locked = GlobalLock(memory);
        if (!locked) {
            GlobalFree(memory);
            return false;
        }
        std::memcpy(locked, bytes.data(), bytes.size());
        GlobalUnlock(memory);
        const HRESULT streamResult = CreateStreamOnHGlobal(memory, TRUE, &stream);
        if (FAILED(streamResult) || !stream) {
            GlobalFree(memory);
            return false;
        }
        if (FAILED(CoCreateInstance(
            kThumbnailClsidValue, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&provider))) || !provider ||
            FAILED(provider->QueryInterface(IID_PPV_ARGS(&initializer))) || !initializer ||
            FAILED(initializer->Initialize(stream, 0))) {
            healthy = false;
        } else {
            WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
            const HRESULT result = provider->GetThumbnail(128u, &bitmap, &alpha);
            DIBSECTION section{};
            healthy = SUCCEEDED(result) && bitmap && alpha == WTSAT_ARGB &&
                GetObjectW(bitmap, sizeof(section), &section) == sizeof(section) &&
                section.dsBm.bmWidth > 0 && section.dsBm.bmHeight > 0;
            if (healthy && expectWideArtboard) {
                const double ratio = static_cast<double>(section.dsBm.bmWidth) /
                    static_cast<double>(section.dsBm.bmHeight);
                healthy = ratio >= 1.85 && ratio <= 2.15;
            }
        }
        if (bitmap) DeleteObject(bitmap);
        if (initializer) initializer->Release();
        if (provider) provider->Release();
        if (stream) stream->Release();
        return healthy;
    };

    bool healthy = true;
    const std::array<std::pair<std::uint16_t, bool>, 3> cases = {{
        {static_cast<std::uint16_t>(1033u), true},
        {static_cast<std::uint16_t>(1036u), true},
        {static_cast<std::uint16_t>(0u), false},
    }};
    for (const auto& [resourceId, includeEmbeddedThumbnail] : cases) {
        if (!runCase(BuildProviderSelfTestPsd(resourceId, includeEmbeddedThumbnail))) {
            healthy = false;
            break;
        }
    }
    if (healthy) {
        // Embedded Illustrator/XMP preview must win before artboard/PDF fallback.
        healthy = runCase(BuildProviderSelfTestAiXmp(), false);
    }
    if (healthy) {
        // Exercise the PDF-compatible AI fallback, including a marker beyond 4 KiB.
        healthy = runCase(BuildProviderSelfTestAi(), true);
    }
    if (uninitialize) CoUninitialize();
    return healthy;
}

std::wstring ModuleDirectory() {
    std::array<wchar_t, 32768> buffer{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
        static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) return {};
    std::filesystem::path path(buffer.data(), buffer.data() + length);
    return path.parent_path().wstring();
}

std::wstring ReadInstalledProviderPath(const wchar_t* valueName) {
    if (!valueName || !*valueName) return {};
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Qiewer", 0,
            KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return {};
    DWORD type = 0;
    DWORD bytes = 0;
    std::wstring installed;
    if (RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && bytes >= sizeof(wchar_t) &&
        bytes <= 32768u * sizeof(wchar_t)) {
        installed.assign(bytes / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(key, valueName, nullptr, &type,
                reinterpret_cast<LPBYTE>(installed.data()), &bytes) != ERROR_SUCCESS) {
            installed.clear();
        } else if (!installed.empty() && installed.back() == L'\0') {
            installed.pop_back();
        }
    }
    RegCloseKey(key);
    if (!installed.empty() && GetFileAttributesW(installed.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return installed;
    }
    return {};
}

std::wstring ProviderDllPath() {
    // Installed shell extensions use a content-hashed side-by-side DLL name so an
    // upgrade never has to overwrite a module that Explorer still has mapped.
    const std::wstring installed = ReadInstalledProviderPath(L"ShellProviderPath");
    if (!installed.empty()) return installed;
    const std::wstring directory = ModuleDirectory();
    if (directory.empty()) return {};
    return (std::filesystem::path(directory) / kProviderDllName).wstring();
}

std::wstring RasterProviderDllPath() {
    const std::wstring installed = ReadInstalledProviderPath(L"RasterThumbnailProviderPath");
    if (!installed.empty()) return installed;

    // 4.5.75 stored only the raster provider state below Installer. Keep this
    // read-only migration fallback so the Settings repair button still works on
    // an upgraded install before the new registry value is observed.
    HKEY legacyKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
            L"Software\\Qiewer\\Installer\\JpegThumbnailProvider", 0,
            KEY_READ | KEY_WOW64_64KEY, &legacyKey) == ERROR_SUCCESS) {
        DWORD type = 0;
        DWORD bytes = 0;
        if (RegQueryValueExW(legacyKey, L"InstalledDll", nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ) && bytes >= sizeof(wchar_t) &&
            bytes <= 32768u * sizeof(wchar_t)) {
            std::wstring legacy(bytes / sizeof(wchar_t), L'\0');
            if (RegQueryValueExW(legacyKey, L"InstalledDll", nullptr, &type,
                    reinterpret_cast<LPBYTE>(legacy.data()), &bytes) == ERROR_SUCCESS) {
                if (!legacy.empty() && legacy.back() == L'\0') legacy.pop_back();
                RegCloseKey(legacyKey);
                if (!legacy.empty() && GetFileAttributesW(legacy.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    return legacy;
                }
                legacyKey = nullptr;
            }
        }
        if (legacyKey) RegCloseKey(legacyKey);
    }

    const std::wstring directory = ModuleDirectory();
    if (directory.empty()) return {};
    return (std::filesystem::path(directory) / kRasterProviderDllName).wstring();
}

std::wstring NormalizePath(const std::wstring& value) {
    if (value.empty()) return {};
    std::array<wchar_t, 32768> buffer{};
    const DWORD length = GetFullPathNameW(value.c_str(), static_cast<DWORD>(buffer.size()),
        buffer.data(), nullptr);
    if (length == 0 || length >= buffer.size()) return value;
    std::wstring result(buffer.data(), length);
    while (result.size() > 3 && (result.back() == L'\\' || result.back() == L'/')) {
        result.pop_back();
    }
    return result;
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    const std::wstring a = NormalizePath(left);
    const std::wstring b = NormalizePath(right);
    return !a.empty() && !b.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool ReadRegistryString(HKEY root, const std::wstring& keyPath,
    const wchar_t* valueName, std::wstring& value) {
    value.clear();
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &key);
    if (opened != ERROR_SUCCESS) return false;
    DWORD type = 0;
    DWORD bytes = 0;
    LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || bytes == 0 ||
        bytes > 1024u * sizeof(wchar_t)) {
        RegCloseKey(key);
        return false;
    }
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    status = RegQueryValueExW(key, valueName, nullptr, &type,
        reinterpret_cast<LPBYTE>(buffer.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) return false;
    if (!buffer.empty() && buffer.back() == L'\0') buffer.pop_back();
    value = std::move(buffer);
    return true;
}

std::wstring CurrentHandlerKeyPath(const std::wstring& extension) {
    return std::wstring(kShellExRoot) + extension + L"\\ShellEx\\" + kThumbnailHandlerId;
}

std::wstring EffectiveHandlerKeyPath(const std::wstring& extension) {
    return std::wstring(L"SystemFileAssociations\\") + extension +
        L"\\ShellEx\\" + kThumbnailHandlerId;
}

std::wstring UserDirectHandlerKeyPath(const std::wstring& extension) {
    return std::wstring(L"Software\\Classes\\") + extension +
        L"\\ShellEx\\" + kThumbnailHandlerId;
}

std::wstring UserSystemHandlerKeyPath(const std::wstring& extension) {
    return std::wstring(L"Software\\Classes\\SystemFileAssociations\\") + extension +
        L"\\ShellEx\\" + kThumbnailHandlerId;
}

std::wstring EffectiveDirectHandlerKeyPath(const std::wstring& extension) {
    return extension + L"\\ShellEx\\" + kThumbnailHandlerId;
}

std::wstring EffectiveSystemHandlerKeyPath(const std::wstring& extension) {
    return std::wstring(L"SystemFileAssociations\\") + extension +
        L"\\ShellEx\\" + kThumbnailHandlerId;
}

std::wstring BackupKeyPath(const std::wstring& extension) {
    return std::wstring(L"Software\\Qiewer\\ThumbnailBackup\\") + extension;
}

std::wstring TakeoverBackupKeyPath(const std::wstring& extension) {
    return std::wstring(L"Software\\Qiewer\\ThumbnailTakeoverBackup\\") + extension;
}

constexpr wchar_t kPsbPhotoshopOverlayCaptured[] = L"PsbPhotoshopOverlayCaptured";
constexpr wchar_t kPsbPhotoshopOverlayHadPrevious[] = L"PsbPhotoshopOverlayHadPrevious";
constexpr wchar_t kPsbPhotoshopOverlayPreviousRaw[] = L"PsbPhotoshopOverlayPreviousRaw";
constexpr wchar_t kPsbPhotoshopOverlayDerivedValue[] = L"PsbPhotoshopOverlayDerivedValue";
constexpr wchar_t kQiewerObjOverlayCaptured[] = L"QiewerObjProgIdOverlayCaptured";
constexpr wchar_t kQiewerObjOverlayHadPrevious[] = L"QiewerObjProgIdOverlayHadPrevious";
constexpr wchar_t kQiewerObjOverlayPreviousRaw[] = L"QiewerObjProgIdOverlayPreviousRaw";
constexpr wchar_t kQiewerObjOverlayDerivedValue[] = L"QiewerObjProgIdOverlayDerivedValue";

ThumbnailRegistryReadResult ReadRawValueFromOpenKey(HKEY key, const wchar_t* valueName,
    ThumbnailRegistryValue& value) {
    value = {};
    DWORD type = 0;
    DWORD bytes = 0;
    LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes);
    if (status == ERROR_FILE_NOT_FOUND) return ThumbnailRegistryReadResult::Missing;
    if (status != ERROR_SUCCESS) return ThumbnailRegistryReadResult::Error;

    value.type = type;
    value.data.resize(bytes);
    status = RegQueryValueExW(key, valueName, nullptr, &type,
        value.data.empty() ? nullptr : reinterpret_cast<LPBYTE>(value.data.data()), &bytes);
    if (status == ERROR_FILE_NOT_FOUND) {
        value = {};
        return ThumbnailRegistryReadResult::Missing;
    }
    if (status != ERROR_SUCCESS) {
        value = {};
        return ThumbnailRegistryReadResult::Error;
    }
    if (bytes != value.data.size()) value.data.resize(bytes);
    value.type = type;
    value.present = true;
    return ThumbnailRegistryReadResult::Present;
}

ThumbnailRegistryReadResult ReadRegistryRawValue(HKEY root, const std::wstring& keyPath,
    const wchar_t* valueName, ThumbnailRegistryValue& value) {
    value = {};
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_READ | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) {
        return ThumbnailRegistryReadResult::Missing;
    }
    if (opened != ERROR_SUCCESS) return ThumbnailRegistryReadResult::Error;
    const ThumbnailRegistryReadResult result = ReadRawValueFromOpenKey(key, valueName, value);
    RegCloseKey(key);
    return result;
}

bool WriteRegistryRawValue(HKEY root, const std::wstring& keyPath, const wchar_t* valueName,
    const ThumbnailRegistryValue& value) {
    if (!value.present || value.data.size() > 0xffffffffu) return false;
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(root, keyPath.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return false;
    const LSTATUS status = RegSetValueExW(key, valueName, 0, value.type,
        value.data.empty() ? nullptr : reinterpret_cast<const BYTE*>(value.data.data()),
        static_cast<DWORD>(value.data.size()));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool RegistryValueAsString(const ThumbnailRegistryValue& value, std::wstring& text) {
    text.clear();
    if (!value.present || (value.type != REG_SZ && value.type != REG_EXPAND_SZ) ||
        value.data.size() % sizeof(wchar_t) != 0u) {
        return false;
    }
    text.resize(value.data.size() / sizeof(wchar_t));
    if (!text.empty()) {
        std::memcpy(text.data(), value.data.data(), value.data.size());
        if (text.back() == L'\0') text.pop_back();
    }
    return true;
}

ThumbnailRegistryReadResult ReadRegistryDefaultValue(HKEY root,
    const std::wstring& keyPath, std::wstring& value) {
    value.clear();
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_READ | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) {
        return ThumbnailRegistryReadResult::Missing;
    }
    if (opened != ERROR_SUCCESS) return ThumbnailRegistryReadResult::Error;
    DWORD type = 0;
    DWORD bytes = 0;
    LSTATUS status = RegQueryValueExW(key, nullptr, nullptr, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        bytes > 1024u * sizeof(wchar_t)) {
        RegCloseKey(key);
        return status == ERROR_FILE_NOT_FOUND
            ? ThumbnailRegistryReadResult::Missing : ThumbnailRegistryReadResult::Error;
    }
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    status = RegQueryValueExW(key, nullptr, nullptr, &type,
        buffer.empty() ? nullptr : reinterpret_cast<LPBYTE>(buffer.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) return ThumbnailRegistryReadResult::Error;
    if (!buffer.empty() && buffer.back() == L'\0') buffer.pop_back();
    value = std::move(buffer);
    return ThumbnailRegistryReadResult::Present;
}


ThumbnailRegistryReadResult ReadRegistryNamedStringValue(HKEY root,
    const std::wstring& keyPath, const wchar_t* valueName, std::wstring& value) {
    value.clear();
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_READ | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) {
        return ThumbnailRegistryReadResult::Missing;
    }
    if (opened != ERROR_SUCCESS) return ThumbnailRegistryReadResult::Error;
    DWORD type = 0;
    DWORD bytes = 0;
    LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes);
    if (status == ERROR_FILE_NOT_FOUND) {
        RegCloseKey(key);
        return ThumbnailRegistryReadResult::Missing;
    }
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        bytes > 1024u * sizeof(wchar_t)) {
        RegCloseKey(key);
        return ThumbnailRegistryReadResult::Error;
    }
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    status = RegQueryValueExW(key, valueName, nullptr, &type,
        buffer.empty() ? nullptr : reinterpret_cast<LPBYTE>(buffer.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) return ThumbnailRegistryReadResult::Error;
    if (!buffer.empty() && buffer.back() == L'\0') buffer.pop_back();
    value = std::move(buffer);
    return ThumbnailRegistryReadResult::Present;
}
bool WriteRegistryDefaultValue(HKEY root, const std::wstring& keyPath,
    const std::wstring& value) {
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(root, keyPath.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return false;
    const DWORD bytes = static_cast<DWORD>((value.size() + 1u) * sizeof(wchar_t));
    const LSTATUS written = RegSetValueExW(key, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return written == ERROR_SUCCESS;
}

bool DeleteRegistryValues(HKEY root, const std::wstring& keyPath,
    const wchar_t* const* valueNames, std::size_t valueCount) {
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) return false;

    bool ok = true;
    for (std::size_t index = 0; index < valueCount; ++index) {
        const LSTATUS deleted = RegDeleteValueW(key, valueNames[index]);
        if (deleted != ERROR_SUCCESS && deleted != ERROR_FILE_NOT_FOUND) ok = false;
    }
    RegCloseKey(key);
    return ok;
}

bool DeleteRegistryStringValueIfOwned(HKEY root, const std::wstring& keyPath,
    const wchar_t* valueName, const std::wstring& expected) {
    if (expected.empty()) return true;
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_READ | KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) return false;

    ThumbnailRegistryValue current;
    const ThumbnailRegistryReadResult read = ReadRawValueFromOpenKey(key, valueName, current);
    if (read == ThumbnailRegistryReadResult::Missing) {
        RegCloseKey(key);
        return true;
    }
    if (read != ThumbnailRegistryReadResult::Present) {
        RegCloseKey(key);
        return false;
    }
    std::wstring currentText;
    if (!RegistryValueAsString(current, currentText) ||
        _wcsicmp(currentText.c_str(), expected.c_str()) != 0) {
        RegCloseKey(key);
        return true;
    }

    const LSTATUS deleted = RegDeleteValueW(key, valueName);
    RegCloseKey(key);
    return deleted == ERROR_SUCCESS || deleted == ERROR_FILE_NOT_FOUND;
}

bool ReadRegistryDword(HKEY root, const std::wstring& keyPath,
    const wchar_t* valueName, DWORD& value) {
    value = 0;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, keyPath.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &key) !=
        ERROR_SUCCESS) return false;
    DWORD type = 0;
    DWORD bytes = sizeof(value);
    const LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type,
        reinterpret_cast<LPBYTE>(&value), &bytes);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_DWORD && bytes == sizeof(value);
}

bool WriteRegistryDword(HKEY root, const std::wstring& keyPath,
    const wchar_t* valueName, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, keyPath.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const LSTATUS status = RegSetValueExW(key, valueName, 0, REG_DWORD,
        reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool WriteRegistryStringValue(HKEY root, const std::wstring& keyPath,
    const wchar_t* valueName, const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, keyPath.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const DWORD bytes = static_cast<DWORD>((value.size() + 1u) * sizeof(wchar_t));
    const LSTATUS status = RegSetValueExW(key, valueName, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool DeleteRegistryValue(HKEY root, const std::wstring& keyPath, const wchar_t* valueName) {
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) return false;
    const LSTATUS status = RegDeleteValueW(key, valueName);
    RegCloseKey(key);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

// Handler keys are shared registry containers. The historical helper name is
// retained for callers, but it deliberately never prunes the container: a
// named value or child key may be created after enumeration, and deleting the
// key would be an unsafe recursive ownership assumption. Verify the expected
// default and delete it on the same opened handle instead.
bool DeleteRegistryDefaultAndPruneEmptyKey(HKEY root, const std::wstring& keyPath,
    const std::wstring& expectedOwned) {
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_READ | KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) return false;

    ThumbnailRegistryValue current;
    const ThumbnailRegistryReadResult read = ReadRawValueFromOpenKey(key, nullptr, current);
    if (read == ThumbnailRegistryReadResult::Missing) {
        RegCloseKey(key);
        return true;
    }
    if (read != ThumbnailRegistryReadResult::Present) {
        RegCloseKey(key);
        return false;
    }
    std::wstring currentText;
    if (!RegistryValueAsString(current, currentText) ||
        _wcsicmp(currentText.c_str(), expectedOwned.c_str()) != 0) {
        RegCloseKey(key);
        return true;
    }

    const LSTATUS deleted = RegDeleteValueW(key, nullptr);
    if (deleted != ERROR_SUCCESS && deleted != ERROR_FILE_NOT_FOUND) {
        RegCloseKey(key);
        return false;
    }
    // A concurrent writer can publish a new default immediately after the
    // delete. Observe that result while retaining the same key handle; leave
    // the shared container in place regardless.
    ThumbnailRegistryValue after;
    const ThumbnailRegistryReadResult verify = ReadRawValueFromOpenKey(key, nullptr, after);
    RegCloseKey(key);
    return verify == ThumbnailRegistryReadResult::Missing;
}


std::wstring ActualDefaultProgIdForExtension(const std::wstring& extension) {
    // OpenWithProgids only advertises candidates and must never count as the
    // Windows default. Prefer Explorer's UserChoice; if it is absent, use the
    // extension's actual class default. If both are absent there is no default.
    const std::wstring userChoice =
        std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\") +
        extension + L"\\UserChoice";
    std::wstring progId;
    const ThumbnailRegistryReadResult userChoiceRead = ReadRegistryNamedStringValue(
        HKEY_CURRENT_USER, userChoice, L"ProgId", progId);
    if (userChoiceRead == ThumbnailRegistryReadResult::Present && !progId.empty()) return progId;
    progId.clear();
    const ThumbnailRegistryReadResult classRead = ReadRegistryDefaultValue(
        HKEY_CLASSES_ROOT, extension, progId);
    if (classRead == ThumbnailRegistryReadResult::Present && !progId.empty()) return progId;
    return {};
}

enum class ExecutableCommandProbeResult {
    Missing,
    Invalid,
    OtherExecutable,
    ValidExecutable,
};

struct ProgIdOverlayBackupSpec {
    const wchar_t* extension;
    const wchar_t* userPath;
    const wchar_t* capturedName;
    const wchar_t* hadPreviousName;
    const wchar_t* previousRawName;
    const wchar_t* derivedValueName;
};

constexpr ProgIdOverlayBackupSpec kPsbPhotoshopOverlaySpec = {
    L".psb",
    L"Software\\Classes\\SystemFileAssociations\\.psb",
    kPsbPhotoshopOverlayCaptured,
    kPsbPhotoshopOverlayHadPrevious,
    kPsbPhotoshopOverlayPreviousRaw,
    kPsbPhotoshopOverlayDerivedValue,
};

constexpr ProgIdOverlayBackupSpec kQiewerObjOverlaySpec = {
    L".obj",
    L"Software\\Classes\\Qiewer.OBJ",
    kQiewerObjOverlayCaptured,
    kQiewerObjOverlayHadPrevious,
    kQiewerObjOverlayPreviousRaw,
    kQiewerObjOverlayDerivedValue,
};

bool IsAbsoluteWindowsPath(const std::wstring& path) {
    if (path.size() >= 3u &&
        ((path[0] >= L'A' && path[0] <= L'Z') ||
            (path[0] >= L'a' && path[0] <= L'z')) &&
        path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
        return true;
    }
    return path.size() >= 2u && path[0] == L'\\' && path[1] == L'\\';
}

bool ExpandWindowsEnvironmentString(const std::wstring& value, std::wstring& expanded) {
    expanded.clear();
    std::vector<wchar_t> buffer(256u, L'\0');
    for (;;) {
        const DWORD required = ExpandEnvironmentStringsW(
            value.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
        if (required == 0u) return false;
        if (required > buffer.size()) {
            buffer.resize(required);
            continue;
        }
        expanded.assign(buffer.data(), required > 0u ? required - 1u : 0u);
        return true;
    }
}

bool NormalizeExistingAbsoluteExecutable(const std::wstring& candidate,
    std::wstring& normalized) {
    normalized.clear();
    if (!IsAbsoluteWindowsPath(candidate)) return false;

    std::vector<wchar_t> buffer(32768u, L'\0');
    for (;;) {
        const DWORD length = GetFullPathNameW(candidate.c_str(),
            static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
        if (length == 0u) return false;
        if (length >= buffer.size()) {
            buffer.resize(static_cast<std::size_t>(length) + 1u);
            continue;
        }
        normalized.assign(buffer.data(), length);
        break;
    }
    if (!IsAbsoluteWindowsPath(normalized)) return false;
    const DWORD attributes = GetFileAttributesW(normalized.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u;
}

ExecutableCommandProbeResult ProbeNamedExecutableCommandInRoot(HKEY root,
    const std::wstring& commandPath, const wchar_t* expectedExeName,
    std::wstring& executable) {
    executable.clear();
    std::wstring command;
    const ThumbnailRegistryReadResult commandRead = ReadRegistryDefaultValue(
        root, commandPath, command);
    if (commandRead == ThumbnailRegistryReadResult::Missing) {
        return ExecutableCommandProbeResult::Missing;
    }
    if (commandRead != ThumbnailRegistryReadResult::Present) {
        return ExecutableCommandProbeResult::Invalid;
    }

    std::wstring expandedCommand;
    if (!ExpandWindowsEnvironmentString(command, expandedCommand) ||
        expandedCommand.empty()) {
        return ExecutableCommandProbeResult::Invalid;
    }
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(expandedCommand.c_str(), &argumentCount);
    if (!arguments || argumentCount <= 0 || !arguments[0] || !*arguments[0]) {
        if (arguments) LocalFree(arguments);
        return ExecutableCommandProbeResult::Invalid;
    }
    const std::wstring candidate(arguments[0]);
    LocalFree(arguments);

    std::wstring normalized;
    if (!NormalizeExistingAbsoluteExecutable(candidate, normalized)) {
        return ExecutableCommandProbeResult::Invalid;
    }
    const std::size_t slash = normalized.find_last_of(L"\\/");
    const std::wstring filename = slash == std::wstring::npos
        ? normalized : normalized.substr(slash + 1u);
    if (_wcsicmp(filename.c_str(), expectedExeName) != 0) {
        return ExecutableCommandProbeResult::OtherExecutable;
    }
    executable = std::move(normalized);
    return ExecutableCommandProbeResult::ValidExecutable;
}

ExecutableCommandProbeResult ProbePhotoshopCommand(const std::wstring& progId,
    std::wstring& executable) {
    executable.clear();
    if (progId.empty()) return ExecutableCommandProbeResult::Invalid;
    return ProbeNamedExecutableCommandInRoot(
        HKEY_CLASSES_ROOT, progId + L"\\shell\\open\\command", L"Photoshop.exe", executable);
}

bool ResolvePsbPhotoshopExecutable(const std::wstring& psbProgId,
    std::wstring& executable) {
    executable.clear();
    const ExecutableCommandProbeResult psbResult = ProbePhotoshopCommand(
        psbProgId, executable);
    if (psbResult == ExecutableCommandProbeResult::ValidExecutable) return true;

    // Adobe installations can publish Photoshop.PSBFile as a shell-only class
    // without an open command. Permit the PSD command fallback only for that
    // exact class and only when the PSB command is genuinely missing. An error,
    // malformed command or another executable must never be bridged to PSB.
    if (_wcsicmp(psbProgId.c_str(), L"Photoshop.PSBFile") != 0 ||
        psbResult != ExecutableCommandProbeResult::Missing) {
        executable.clear();
        return false;
    }

    const std::wstring psdProgId = ActualDefaultProgIdForExtension(L".psd");
    if (psdProgId.empty()) return false;
    std::wstring psdExecutable;
    if (ProbePhotoshopCommand(psdProgId, psdExecutable) !=
            ExecutableCommandProbeResult::ValidExecutable) {
        return false;
    }
    executable = std::move(psdExecutable);
    return true;
}

bool ResolveQiewerObjExecutable(std::wstring& executable) {
    executable.clear();
    const wchar_t* classesSubkey = L"Software\\Classes\\Qiewer.OBJ\\shell\\open\\command";
    const struct {
        HKEY root;
        const wchar_t* path;
    } probes[] = {
        {HKEY_CURRENT_USER, classesSubkey},
        {HKEY_CLASSES_ROOT, L"Qiewer.OBJ\\shell\\open\\command"},
        {HKEY_LOCAL_MACHINE, classesSubkey},
    };
    for (const auto& probe : probes) {
        const ExecutableCommandProbeResult result = ProbeNamedExecutableCommandInRoot(
            probe.root, probe.path, L"Qiewer.exe", executable);
        if (result == ExecutableCommandProbeResult::ValidExecutable) return true;
        if (result != ExecutableCommandProbeResult::Missing) return false;
    }
    return false;
}

bool HasObjImagePerceivedType() {
    auto isImageType = [](HKEY root, const wchar_t* path, bool& decided, bool& isImage) {
        decided = false;
        isImage = false;
        std::wstring value;
        const ThumbnailRegistryReadResult read = ReadRegistryNamedStringValue(
            root, path, L"PerceivedType", value);
        if (read == ThumbnailRegistryReadResult::Missing) return true;
        decided = true;
        if (read != ThumbnailRegistryReadResult::Present) return false;
        isImage = _wcsicmp(value.c_str(), L"image") == 0;
        return true;
    };
    bool decided = false;
    bool isImage = false;
    if (!isImageType(HKEY_CLASSES_ROOT, L".obj", decided, isImage)) return false;
    if (decided) return isImage;
    if (!isImageType(HKEY_LOCAL_MACHINE, L"Software\\Classes\\.obj", decided, isImage)) return false;
    if (decided) return isImage;
    if (!isImageType(HKEY_CURRENT_USER, L"Software\\Classes\\.obj", decided, isImage)) return false;
    return decided && isImage;
}

bool ReadOverlayValue(HKEY root, const std::wstring& keyPath,
    ThumbnailRegistryValue& value, std::wstring& text) {
    text.clear();
    const ThumbnailRegistryReadResult result = ReadRegistryRawValue(
        root, keyPath, L"TypeOverlay", value);
    if (result == ThumbnailRegistryReadResult::Missing) {
        value = {};
        return true;
    }
    if (result != ThumbnailRegistryReadResult::Present) return false;
    return RegistryValueAsString(value, text);
}

bool HasExternalNonEmptyOverlay(HKEY root, const std::wstring& keyPath,
    const std::wstring& allowedOwnedValue, bool& external) {
    external = false;
    ThumbnailRegistryValue value;
    std::wstring text;
    if (!ReadOverlayValue(root, keyPath, value, text)) return false;
    if (value.present && !text.empty() &&
        (allowedOwnedValue.empty() || value.type != REG_SZ ||
            text != allowedOwnedValue)) {
        external = true;
    }
    return true;
}

bool ReadOverlayBackupDword(const std::wstring& backup, const wchar_t* valueName,
    bool& present, DWORD& value) {
    present = false;
    value = 0u;
    ThumbnailRegistryValue raw;
    const ThumbnailRegistryReadResult result = ReadRegistryRawValue(
        HKEY_CURRENT_USER, backup, valueName, raw);
    if (result == ThumbnailRegistryReadResult::Missing) return true;
    if (result != ThumbnailRegistryReadResult::Present ||
        raw.type != REG_DWORD || raw.data.size() != sizeof(DWORD)) {
        return false;
    }
    std::memcpy(&value, raw.data.data(), sizeof(value));
    present = true;
    return true;
}

bool DeleteProgIdOverlayBackup(const ProgIdOverlayBackupSpec& spec) {
    const std::array<const wchar_t*, 4u> backupValues = {
        spec.capturedName,
        spec.hadPreviousName,
        spec.previousRawName,
        spec.derivedValueName};
    return DeleteRegistryValues(HKEY_CURRENT_USER,
        TakeoverBackupKeyPath(spec.extension), backupValues.data(), backupValues.size());
}

bool PrepareProgIdOverlayBackup(const ProgIdOverlayBackupSpec& spec,
    const std::wstring& derivedValue) {
    const std::wstring backup = TakeoverBackupKeyPath(spec.extension);
    bool capturedPresent = false;
    DWORD captured = 0u;
    if (!ReadOverlayBackupDword(backup, spec.capturedName,
            capturedPresent, captured)) {
        return false;
    }
    if (capturedPresent && captured != 0u) return false;
    if (!DeleteProgIdOverlayBackup(spec)) return false;

    ThumbnailRegistryValue previous;
    std::wstring previousText;
    const ThumbnailRegistryReadResult currentRead = ReadRegistryRawValue(
        HKEY_CURRENT_USER, spec.userPath, L"TypeOverlay", previous);
    if (currentRead == ThumbnailRegistryReadResult::Error) return false;
    if (currentRead == ThumbnailRegistryReadResult::Present &&
        !RegistryValueAsString(previous, previousText)) {
        // TypeOverlay is expected to be a string. Refuse to overwrite a value
        // whose type cannot be restored byte-for-byte by this owner.
        return false;
    }
    if (currentRead == ThumbnailRegistryReadResult::Present && !previousText.empty()) {
        // A concurrent writer may have published a foreign non-empty value
        // after the caller's ownership checks. Never capture or replace it.
        return false;
    }
    if (currentRead == ThumbnailRegistryReadResult::Present) {
        if (!WriteRegistryRawValue(HKEY_CURRENT_USER, backup,
                spec.previousRawName, previous)) return false;
    } else if (!DeleteRegistryValue(HKEY_CURRENT_USER, backup,
            spec.previousRawName)) {
        return false;
    }
    if (!WriteRegistryDword(HKEY_CURRENT_USER, backup,
            spec.hadPreviousName,
            currentRead == ThumbnailRegistryReadResult::Present ? 1u : 0u)) {
        return false;
    }
    if (!WriteRegistryStringValue(HKEY_CURRENT_USER, backup,
            spec.derivedValueName, derivedValue)) {
        return false;
    }
    // Mark the backup complete before changing the target. If the target write
    // fails or the process stops, the next owner pass still has full evidence.
    return WriteRegistryDword(HKEY_CURRENT_USER, backup,
        spec.capturedName, 1u);
}

bool RestoreProgIdOverlay(const ProgIdOverlayBackupSpec& spec, bool* changed = nullptr) {
    const std::wstring backup = TakeoverBackupKeyPath(spec.extension);
    bool capturedPresent = false;
    DWORD captured = 0u;
    if (!ReadOverlayBackupDword(backup, spec.capturedName,
            capturedPresent, captured)) {
        return false;
    }
    if (!capturedPresent || captured == 0u) {
        return capturedPresent ? DeleteProgIdOverlayBackup(spec) : true;
    }

    std::wstring derivedValue;
    if (ReadRegistryNamedStringValue(HKEY_CURRENT_USER, backup,
            spec.derivedValueName, derivedValue) !=
        ThumbnailRegistryReadResult::Present) {
        return false;
    }

    ThumbnailRegistryValue current;
    std::wstring currentText;
    const ThumbnailRegistryReadResult currentRead = ReadRegistryRawValue(
        HKEY_CURRENT_USER, spec.userPath, L"TypeOverlay", current);
    if (currentRead == ThumbnailRegistryReadResult::Error) return false;
    bool stillOwned = false;
    if (currentRead == ThumbnailRegistryReadResult::Present) {
        if (!RegistryValueAsString(current, currentText)) return false;
        stillOwned = current.type == REG_SZ && currentText == derivedValue;
    }

    bool restoreOk = true;
    if (stillOwned) {
        bool hadPreviousPresent = false;
        DWORD hadPrevious = 0u;
        if (!ReadOverlayBackupDword(backup, spec.hadPreviousName,
                hadPreviousPresent, hadPrevious) || !hadPreviousPresent) {
            return false;
        }
        if (hadPrevious == 0u) {
            restoreOk = DeleteRegistryValue(HKEY_CURRENT_USER,
                spec.userPath, L"TypeOverlay");
        } else {
            ThumbnailRegistryValue previous;
            if (ReadRegistryRawValue(HKEY_CURRENT_USER, backup,
                    spec.previousRawName, previous) !=
                ThumbnailRegistryReadResult::Present) {
                return false;
            }
            std::wstring previousText;
            if (!RegistryValueAsString(previous, previousText)) return false;
            restoreOk = WriteRegistryRawValue(HKEY_CURRENT_USER,
                spec.userPath, L"TypeOverlay", previous);
        }
        if (restoreOk && changed) *changed = true;
    }
    // A non-owned current value is external state. Leave it untouched but
    // release our marker; a failed target restore retains all evidence.
    if (!restoreOk) return false;
    return DeleteProgIdOverlayBackup(spec);
}

bool RestorePsbPhotoshopOverlay(bool* changed = nullptr) {
    return RestoreProgIdOverlay(kPsbPhotoshopOverlaySpec, changed);
}

bool RestoreQiewerObjProgIdOverlay(bool* changed = nullptr) {
    return RestoreProgIdOverlay(kQiewerObjOverlaySpec, changed);
}

bool ReadProgIdOverlayOwnedState(const ProgIdOverlayBackupSpec& spec,
    std::wstring& ownedDerived, bool& ownsCurrent) {
    ownedDerived.clear();
    ownsCurrent = false;
    const std::wstring backup = TakeoverBackupKeyPath(spec.extension);
    bool capturedPresent = false;
    DWORD captured = 0u;
    if (!ReadOverlayBackupDword(backup, spec.capturedName,
            capturedPresent, captured)) {
        return false;
    }
    if (capturedPresent && captured != 0u) {
        if (ReadRegistryNamedStringValue(HKEY_CURRENT_USER, backup,
                spec.derivedValueName, ownedDerived) !=
            ThumbnailRegistryReadResult::Present) {
            return false;
        }
        ThumbnailRegistryValue current;
        std::wstring currentText;
        const ThumbnailRegistryReadResult currentRead = ReadRegistryRawValue(
            HKEY_CURRENT_USER, spec.userPath, L"TypeOverlay", current);
        if (currentRead == ThumbnailRegistryReadResult::Error) return false;
        if (currentRead == ThumbnailRegistryReadResult::Present) {
            if (!RegistryValueAsString(current, currentText)) return false;
            ownsCurrent = current.type == REG_SZ && currentText == ownedDerived;
        }
        if (!ownsCurrent) {
            // The value disappeared or changed owners. Keep the external
            // value and discard only our stale evidence before retrying.
            if (!RestoreProgIdOverlay(spec)) return false;
        }
    }
    return true;
}

bool CommitProgIdOverlayWrite(const ProgIdOverlayBackupSpec& spec,
    const std::wstring& derivedValue, bool* changed) {
    ThumbnailRegistryValue current;
    std::wstring currentText;
    const ThumbnailRegistryReadResult currentRead = ReadRegistryRawValue(
        HKEY_CURRENT_USER, spec.userPath, L"TypeOverlay", current);
    if (currentRead == ThumbnailRegistryReadResult::Error) return false;
    if (currentRead == ThumbnailRegistryReadResult::Present &&
        !RegistryValueAsString(current, currentText)) {
        return false;
    }
    if (currentRead == ThumbnailRegistryReadResult::Present && !currentText.empty()) {
        // A concurrent writer published a non-empty value after the guard.
        return true;
    }
    if (!PrepareProgIdOverlayBackup(spec, derivedValue)) return false;
    if (!WriteRegistryStringValue(HKEY_CURRENT_USER, spec.userPath,
            L"TypeOverlay", derivedValue)) {
        return false;
    }
    if (changed) *changed = true;
    return true;
}

bool SynchronizePsbPhotoshopOverlay(const std::wstring& actualDefault,
    bool* changed = nullptr) {
    const std::wstring userPath = kPsbPhotoshopOverlaySpec.userPath;
    const std::wstring directUserPath = L"Software\\Classes\\.psb";
    const std::wstring directMachinePath = L"Software\\Classes\\.psb";
    const std::wstring effectiveDirectPath = L".psb";
    const std::wstring systemMachinePath =
        L"Software\\Classes\\SystemFileAssociations\\.psb";
    const std::wstring effectiveSystemPath = L"SystemFileAssociations\\.psb";

    std::wstring ownedDerived;
    bool ownsCurrent = false;
    if (!ReadProgIdOverlayOwnedState(kPsbPhotoshopOverlaySpec, ownedDerived, ownsCurrent)) {
        return false;
    }

    std::wstring executable;
    const bool photoshopDefault = !actualDefault.empty() &&
        ResolvePsbPhotoshopExecutable(actualDefault, executable);
    if (!photoshopDefault) {
        return RestorePsbPhotoshopOverlay(changed);
    }
    const std::wstring derivedValue = executable + L",1";

    bool external = false;
    if (!HasExternalNonEmptyOverlay(HKEY_CURRENT_USER, directUserPath,
            {}, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_CLASSES_ROOT, effectiveDirectPath,
            {}, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_LOCAL_MACHINE, directMachinePath,
            {}, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }
    const std::wstring ownedValueForGuard = ownsCurrent ? ownedDerived : L"";
    if (!HasExternalNonEmptyOverlay(HKEY_CURRENT_USER, userPath,
            ownedValueForGuard, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_CLASSES_ROOT, effectiveSystemPath,
            ownedValueForGuard, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_LOCAL_MACHINE, systemMachinePath,
            ownedValueForGuard, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_CLASSES_ROOT, actualDefault,
            {}, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_LOCAL_MACHINE,
            L"Software\\Classes\\" + actualDefault, {}, external) || external) {
        return external ? RestorePsbPhotoshopOverlay(changed) : false;
    }

    if (ownsCurrent && _wcsicmp(ownedDerived.c_str(), derivedValue.c_str()) == 0) {
        return true;
    }
    if (ownsCurrent && !RestorePsbPhotoshopOverlay(changed)) return false;
    return CommitProgIdOverlayWrite(kPsbPhotoshopOverlaySpec, derivedValue, changed);
}

bool SynchronizeQiewerObjProgIdOverlay(const std::wstring& actualDefault,
    bool* changed = nullptr) {
    std::wstring ownedDerived;
    bool ownsCurrent = false;
    if (!ReadProgIdOverlayOwnedState(kQiewerObjOverlaySpec, ownedDerived, ownsCurrent)) {
        return false;
    }

    // Windows commonly registers HKLM\...\Classes\.obj\PerceivedType=Image,
    // which causes Explorer to inherit SystemFileAssociations\image's empty
    // TypeOverlay suppression. Only set TypeOverlay on Qiewer's own Qiewer.OBJ
    // ProgID when Qiewer.OBJ is the actual default and .obj carries image type.
    std::wstring executable;
    const bool qiewerObjDefault = _wcsicmp(actualDefault.c_str(), L"Qiewer.OBJ") == 0;
    if (!qiewerObjDefault || !HasObjImagePerceivedType() ||
        !ResolveQiewerObjExecutable(executable)) {
        return RestoreQiewerObjProgIdOverlay(changed);
    }
    const std::wstring derivedValue = executable + L",0";

    bool external = false;
    const std::wstring ownedValueForGuard = ownsCurrent ? ownedDerived : L"";
    if (!HasExternalNonEmptyOverlay(HKEY_CURRENT_USER, kQiewerObjOverlaySpec.userPath,
            ownedValueForGuard, external) || external) {
        return external ? RestoreQiewerObjProgIdOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_CLASSES_ROOT, L"Qiewer.OBJ",
            ownedValueForGuard, external) || external) {
        return external ? RestoreQiewerObjProgIdOverlay(changed) : false;
    }
    if (!HasExternalNonEmptyOverlay(HKEY_LOCAL_MACHINE, kQiewerObjOverlaySpec.userPath,
            {}, external) || external) {
        return external ? RestoreQiewerObjProgIdOverlay(changed) : false;
    }

    if (ownsCurrent && _wcsicmp(ownedDerived.c_str(), derivedValue.c_str()) == 0) {
        return true;
    }
    if (ownsCurrent && !RestoreQiewerObjProgIdOverlay(changed)) return false;
    return CommitProgIdOverlayWrite(kQiewerObjOverlaySpec, derivedValue, changed);
}

bool BackupTypeOverlayOnce(const std::wstring& extension, const wchar_t* prefix,
    const std::wstring& userPath) {
    const std::wstring backup = TakeoverBackupKeyPath(extension);
    const std::wstring capturedName = std::wstring(prefix) + L"Captured";
    const std::wstring hadName = std::wstring(prefix) + L"HadPrevious";
    const std::wstring valueName = std::wstring(prefix) + L"PreviousValue";
    DWORD captured = 0;
    if (ReadRegistryDword(HKEY_CURRENT_USER, backup, capturedName.c_str(), captured) && captured != 0)
        return true;

    std::wstring current;
    const ThumbnailRegistryReadResult read = ReadRegistryNamedStringValue(
        HKEY_CURRENT_USER, userPath, L"TypeOverlay", current);
    if (read == ThumbnailRegistryReadResult::Error) return false;
    if (read == ThumbnailRegistryReadResult::Present) {
        if (!WriteRegistryStringValue(HKEY_CURRENT_USER, backup, valueName.c_str(), current)) return false;
    } else if (!DeleteRegistryValue(HKEY_CURRENT_USER, backup, valueName.c_str())) {
        return false;
    }
    if (!WriteRegistryDword(HKEY_CURRENT_USER, backup, hadName.c_str(),
            read == ThumbnailRegistryReadResult::Present ? 1u : 0u)) return false;
    return WriteRegistryDword(HKEY_CURRENT_USER, backup, capturedName.c_str(), 1u);
}

bool SuppressShellTypeOverlay(const std::wstring& extension, const wchar_t* prefix,
    const std::wstring& userPath, bool* changed = nullptr) {
    std::wstring current;
    const ThumbnailRegistryReadResult currentRead = ReadRegistryNamedStringValue(
        HKEY_CURRENT_USER, userPath, L"TypeOverlay", current);
    if (currentRead == ThumbnailRegistryReadResult::Error) return false;
    // Nonempty external overlays always take precedence; existing empty values
    // also need no write or new ownership claim.
    if (currentRead == ThumbnailRegistryReadResult::Present) return true;
    if (!BackupTypeOverlayOnce(extension, prefix, userPath)) return false;
    const bool ok = WriteRegistryStringValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay", L"");
    if (ok && changed) *changed = true;
    return ok;
}

bool RestoreManagedTypeOverlay(const std::wstring& extension, const wchar_t* prefix,
    const std::wstring& userPath, bool* changed = nullptr) {
    const std::wstring backup = TakeoverBackupKeyPath(extension);
    const std::wstring capturedName = std::wstring(prefix) + L"Captured";
    const std::wstring hadName = std::wstring(prefix) + L"HadPrevious";
    const std::wstring valueName = std::wstring(prefix) + L"PreviousValue";
    DWORD captured = 0;
    if (!ReadRegistryDword(HKEY_CURRENT_USER, backup, capturedName.c_str(), captured) || captured == 0)
        return true;

    std::wstring current;
    const ThumbnailRegistryReadResult currentRead = ReadRegistryNamedStringValue(
        HKEY_CURRENT_USER, userPath, L"TypeOverlay", current);
    if (currentRead == ThumbnailRegistryReadResult::Error) return false;
    bool ok = true;
    // Restore only while our exact suppression is still present. A non-empty
    // value means Windows/the user/another application has taken ownership.
    if (currentRead == ThumbnailRegistryReadResult::Present && current.empty()) {
        DWORD hadPrevious = 0;
        if (!ReadRegistryDword(HKEY_CURRENT_USER, backup, hadName.c_str(), hadPrevious)) return false;
        if (hadPrevious == 0) {
            ok = DeleteRegistryValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay");
        } else {
            std::wstring previous;
            if (!ReadRegistryString(HKEY_CURRENT_USER, backup, valueName.c_str(), previous)) return false;
            ok = WriteRegistryStringValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay", previous);
        }
        if (ok && changed) *changed = true;
    }
    // A failed restore must retain ownership evidence so the next startup or
    // upgrade can retry instead of turning a recoverable error into data loss.
    if (!ok) return false;
    ok = DeleteRegistryValue(HKEY_CURRENT_USER, backup, capturedName.c_str());
    ok = DeleteRegistryValue(HKEY_CURRENT_USER, backup, hadName.c_str()) && ok;
    ok = DeleteRegistryValue(HKEY_CURRENT_USER, backup, valueName.c_str()) && ok;
    return ok;
}

bool SynchronizeShellTypeOverlayWithActualDefault(const std::wstring& extension,
    bool* changed = nullptr) {
    const std::wstring directPath = std::wstring(L"Software\\Classes\\") + extension;
    const std::wstring systemPath =
        std::wstring(L"Software\\Classes\\SystemFileAssociations\\") + extension;
    bool directChanged = false;
    bool systemChanged = false;
    bool psbChanged = false;

    const std::wstring actualDefault = ActualDefaultProgIdForExtension(extension);

    // A real default application owns its program overlay. Only restore our
    // exact managed suppression, never clear an external nonempty value.
    if (!actualDefault.empty()) {
        const bool direct = RestoreManagedTypeOverlay(
            extension, L"ActualDefaultDirect", directPath, &directChanged);
        const bool system = RestoreManagedTypeOverlay(
            extension, L"ActualDefaultSystem", systemPath, &systemChanged);
        const bool psb = _wcsicmp(extension.c_str(), L".psb") != 0 ||
            SynchronizePsbPhotoshopOverlay(actualDefault, &psbChanged);
        bool objChanged = false;
        const bool obj = _wcsicmp(extension.c_str(), L".obj") != 0 ||
            SynchronizeQiewerObjProgIdOverlay(actualDefault, &objChanged);
        if (changed && (directChanged || systemChanged || psbChanged || objChanged)) *changed = true;
        return direct && system && psb && obj;
    }

    // Rule 3: When no default application exists.
    bool ok = true;
    if (thumbnail_badge_policy::UsesDefaultAwareProgramOverlayReplacement(extension) ||
        extension == L".hdr" || extension == L".pic") {
        const bool direct = SuppressShellTypeOverlay(
            extension, L"ActualDefaultDirect", directPath, &directChanged);
        const bool system = SuppressShellTypeOverlay(
            extension, L"ActualDefaultSystem", systemPath, &systemChanged);
        ok = direct && system;
    } else {
        const bool direct = RestoreManagedTypeOverlay(
            extension, L"ActualDefaultDirect", directPath, &directChanged);
        const bool system = RestoreManagedTypeOverlay(
            extension, L"ActualDefaultSystem", systemPath, &systemChanged);
        ok = direct && system;
    }
    if (_wcsicmp(extension.c_str(), L".psb") == 0) {
        ok = SynchronizePsbPhotoshopOverlay(actualDefault, &psbChanged) && ok;
    }
    bool objChanged = false;
    if (_wcsicmp(extension.c_str(), L".obj") == 0) {
        ok = SynchronizeQiewerObjProgIdOverlay(actualDefault, &objChanged) && ok;
    }
    if (changed && (directChanged || systemChanged || psbChanged || objChanged)) *changed = true;
    return ok;
}

bool RestoreActualDefaultOverlayState(const std::wstring& extension,
    bool* changed = nullptr) {
    const std::wstring directPath = std::wstring(L"Software\\Classes\\") + extension;
    const std::wstring systemPath =
        std::wstring(L"Software\\Classes\\SystemFileAssociations\\") + extension;
    bool directChanged = false;
    bool systemChanged = false;
    bool psbChanged = false;
    bool objChanged = false;
    const bool direct = RestoreManagedTypeOverlay(
        extension, L"ActualDefaultDirect", directPath, &directChanged);
    const bool system = RestoreManagedTypeOverlay(
        extension, L"ActualDefaultSystem", systemPath, &systemChanged);
    const bool psb = _wcsicmp(extension.c_str(), L".psb") != 0 ||
        RestorePsbPhotoshopOverlay(&psbChanged);
    const bool obj = _wcsicmp(extension.c_str(), L".obj") != 0 ||
        RestoreQiewerObjProgIdOverlay(&objChanged);
    if (changed && (directChanged || systemChanged || psbChanged || objChanged)) *changed = true;
    return direct && system && psb && obj;
}

bool IsAnyQiewerThumbnailClsid(const std::wstring& value) {
    // Current providers plus historical raster-provider CLSIDs that must never be
    // restored as a user's previous third-party choice.
    static constexpr std::array<const wchar_t*, 19> clsids = {
        kThumbnailClsid,
        kRasterThumbnailClsid,
        L"{C412FD39-2F40-4A0D-B091-924BAAA99289}",
        L"{D6F91A44-DE6E-4D70-B1D4-B4B80BF42711}",
        L"{A2D3C98D-1B7C-4C0C-9F4A-5C9D4D8E2B31}",
        L"{1B35749A-E425-4093-A2B0-6105FA229688}",
        L"{941ABA94-C031-4E50-8A82-438105714A7A}",
        L"{C33C974B-EB69-45D6-974D-C3D46AFECA3F}",
        L"{17390796-9EF2-4EB9-A67D-664188865DFD}",
        L"{D8E64B27-5C92-4B95-A4E7-31B4B7F8C6A2}",
        L"{9B6A81F4-1A4F-4A74-9EF9-53D9149B82C1}",
        L"{32EE21D9-8A61-4EE6-B5C4-A93CA1CB682F}",
        L"{F73C581D-C0AF-4EC2-99F1-F76AC82C340F}",
        L"{FB62EB11-BECF-4D89-904A-1C8CEF675117}",
        L"{0FE8F3A3-87CF-4EAA-8DFD-14B868FEA605}",
        L"{32EEB9A8-7AEC-4C89-9FB4-631F2E130764}",
        L"{F73C9AE0-41E8-4BC4-9C11-0E448E467A32}",
        L"{FB62E4C3-9360-4914-9CCC-4030C76D095B}",
        L"{0FE8A842-14F1-4EA5-BC48-4878229DA287}"};
    for (const wchar_t* clsid : clsids) {
        if (IsSameThumbnailHandler(value, clsid)) return true;
    }
    return false;
}

bool UsesShellThumbnailProvider(const std::wstring& extension) {
    if (_wcsicmp(extension.c_str(), L".psd") == 0 ||
        _wcsicmp(extension.c_str(), L".psb") == 0 ||
        _wcsicmp(extension.c_str(), L".ai") == 0 ||
        _wcsicmp(extension.c_str(), L".pdf") == 0) return true;
    static constexpr std::array<const wchar_t*, 5> modelExtensions = {
        L".fbx", L".obj", L".stl", L".glb", L".gltf"};
    return std::find_if(modelExtensions.begin(), modelExtensions.end(),
        [&](const wchar_t* item) { return _wcsicmp(extension.c_str(), item) == 0; }) !=
        modelExtensions.end();
}

const wchar_t* ExpectedHandlerForExtension(const std::wstring& extension) {
    return UsesShellThumbnailProvider(extension) ? kThumbnailClsid : kRasterThumbnailClsid;
}

const wchar_t* ExpectedHandlerForIndex(std::size_t index) {
    return index < kManagedExtensions.size()
        ? ExpectedHandlerForExtension(kManagedExtensions[index])
        : kRasterThumbnailClsid;
}

class WindowsThumbnailHandlerRegistryBackend final
    : public ThumbnailHandlerRegistryBackend {
public:
    ThumbnailRegistryReadResult ReadCurrentHandler(const std::wstring& extension,
        std::wstring& value) override {
        return ReadRegistryDefaultValue(HKEY_CURRENT_USER,
            CurrentHandlerKeyPath(extension), value);
    }

    ThumbnailRegistryReadResult ReadCurrentHandlerValue(const std::wstring& extension,
        ThumbnailRegistryValue& value) override {
        return ReadRegistryRawValue(HKEY_CURRENT_USER,
            CurrentHandlerKeyPath(extension), nullptr, value);
    }

    ThumbnailRegistryReadResult ReadEffectiveHandler(const std::wstring& extension,
        std::wstring& value) override {
        return ReadRegistryDefaultValue(HKEY_CLASSES_ROOT,
            EffectiveHandlerKeyPath(extension), value);
    }

    bool WriteCurrentHandler(const std::wstring& extension,
        const std::wstring& value) override {
        return WriteRegistryDefaultValue(HKEY_CURRENT_USER,
            CurrentHandlerKeyPath(extension), value);
    }

    bool WriteCurrentHandlerValue(const std::wstring& extension,
        const ThumbnailRegistryValue& value) override {
        return WriteRegistryRawValue(HKEY_CURRENT_USER,
            CurrentHandlerKeyPath(extension), nullptr, value);
    }

    bool DeleteCurrentHandler(const std::wstring& extension,
        const std::wstring& expectedOwned) override {
        return DeleteRegistryDefaultAndPruneEmptyKey(
            HKEY_CURRENT_USER, CurrentHandlerKeyPath(extension), expectedOwned);
    }

    ThumbnailRegistryReadResult ReadBackup(const std::wstring& extension,
        bool& hadPrevious, ThumbnailRegistryValue& previousHandler) override {
        hadPrevious = false;
        previousHandler = {};
        HKEY key = nullptr;
        const LSTATUS opened = RegOpenKeyExW(HKEY_CURRENT_USER,
            BackupKeyPath(extension).c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &key);
        if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) {
            return ThumbnailRegistryReadResult::Missing;
        }
        if (opened != ERROR_SUCCESS) return ThumbnailRegistryReadResult::Error;
        ThumbnailRegistryValue storedHadPrevious;
        const ThumbnailRegistryReadResult hadResult = ReadRawValueFromOpenKey(
            key, L"HadPrevious", storedHadPrevious);
        if (hadResult != ThumbnailRegistryReadResult::Present ||
            storedHadPrevious.type != REG_DWORD ||
            storedHadPrevious.data.size() != sizeof(DWORD)) {
            RegCloseKey(key);
            return ThumbnailRegistryReadResult::Error;
        }
        DWORD had = 0;
        std::memcpy(&had, storedHadPrevious.data.data(), sizeof(had));
        hadPrevious = had != 0;
        if (hadPrevious) {
            const ThumbnailRegistryReadResult previousResult = ReadRawValueFromOpenKey(
                key, L"PreviousHandler", previousHandler);
            if (previousResult != ThumbnailRegistryReadResult::Present) {
                RegCloseKey(key);
                return ThumbnailRegistryReadResult::Error;
            }
        }
        RegCloseKey(key);
        return ThumbnailRegistryReadResult::Present;
    }

    bool WriteBackup(const std::wstring& extension, bool hadPrevious,
        const ThumbnailRegistryValue& previousHandler) override {
        HKEY key = nullptr;
        const LSTATUS created = RegCreateKeyExW(HKEY_CURRENT_USER,
            BackupKeyPath(extension).c_str(), 0, nullptr, 0,
            KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
        if (created != ERROR_SUCCESS) return false;
        const DWORD storedHadPrevious = hadPrevious ? 1u : 0u;
        LSTATUS status = RegSetValueExW(key, L"HadPrevious", 0, REG_DWORD,
            reinterpret_cast<const BYTE*>(&storedHadPrevious), sizeof(storedHadPrevious));
        if (status == ERROR_SUCCESS && hadPrevious) {
            if (!previousHandler.present || previousHandler.data.size() > 0xffffffffu) {
                status = ERROR_INVALID_DATA;
            } else {
                status = RegSetValueExW(key, L"PreviousHandler", 0, previousHandler.type,
                    previousHandler.data.empty() ? nullptr :
                        reinterpret_cast<const BYTE*>(previousHandler.data.data()),
                    static_cast<DWORD>(previousHandler.data.size()));
            }
        } else if (status == ERROR_SUCCESS) {
            const LSTATUS deleted = RegDeleteValueW(key, L"PreviousHandler");
            if (deleted != ERROR_SUCCESS && deleted != ERROR_FILE_NOT_FOUND) status = deleted;
        }
        RegCloseKey(key);
        return status == ERROR_SUCCESS;
    }

    bool DeleteBackup(const std::wstring& extension) override {
        static constexpr const wchar_t* kBackupValues[] = {
            L"HadPrevious", L"PreviousHandler"};
        return DeleteRegistryValues(HKEY_CURRENT_USER, BackupKeyPath(extension),
            kBackupValues, std::size(kBackupValues));
    }
};

bool ClassRegistrationMatches(HKEY root, const std::wstring& expectedDll) {
    const std::wstring rootPrefix = root == HKEY_CLASSES_ROOT ? L"" : L"Software\\Classes\\";
    const std::wstring inproc = rootPrefix +
        L"CLSID\\{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}\\InprocServer32";
    std::wstring serverPath;
    std::wstring threadingModel;
    std::wstring version;
    const bool haveServer = ReadRegistryString(root, inproc, nullptr, serverPath);
    const bool haveThreading = ReadRegistryString(root, inproc, L"ThreadingModel", threadingModel);
    const bool haveVersion = ReadRegistryString(root, inproc, L"QiewerThumbnailVersion", version);
    return haveServer && haveThreading && haveVersion && SamePath(serverPath, expectedDll) &&
        _wcsicmp(threadingModel.c_str(), L"Apartment") == 0 &&
        _wcsicmp(version.c_str(), kThumbnailVersion) == 0;
}

bool RasterClassRegistrationMatches(HKEY root, const std::wstring& expectedDll) {
    const std::wstring rootPrefix = root == HKEY_CLASSES_ROOT ? L"" : L"Software\\Classes\\";
    const std::wstring clsid = rootPrefix +
        L"CLSID\\{754A66FE-D13E-445B-BA7E-579086FF282B}";
    const std::wstring inproc = clsid + L"\\InprocServer32";
    std::wstring serverPath;
    std::wstring threadingModel;
    std::wstring version;
    return ReadRegistryString(root, inproc, nullptr, serverPath) &&
        ReadRegistryString(root, inproc, L"ThreadingModel", threadingModel) &&
        ReadRegistryString(root, clsid, L"Version", version) &&
        SamePath(serverPath, expectedDll) &&
        _wcsicmp(threadingModel.c_str(), L"Apartment") == 0 &&
        _wcsicmp(version.c_str(), kRasterThumbnailVersion) == 0;
}

HRESULT CallDllRegistration(const char* functionName) {
    const std::wstring path = ProviderDllPath();
    if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    HMODULE module = LoadLibraryW(path.c_str());
    if (!module) return HRESULT_FROM_WIN32(GetLastError());
    const auto function = reinterpret_cast<RegisterFunction>(GetProcAddress(module,
        functionName));
    const HRESULT result = function ? function() : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    FreeLibrary(module);
    return result;
}

bool WritePerUserClassRegistration() {
    const std::wstring dllPath = ProviderDllPath();
    if (dllPath.empty() || GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    HKEY clsid = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kThumbnailClsidKey, 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &clsid, nullptr) != ERROR_SUCCESS) return false;
    const wchar_t description[] = L"Qiewer Thumbnail Provider";
    const LSTATUS descriptionStatus = RegSetValueExW(clsid, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(description), sizeof(description));
    RegCloseKey(clsid);
    if (descriptionStatus != ERROR_SUCCESS) return false;

    const std::wstring inproc = std::wstring(kThumbnailClsidKey) + L"\\InprocServer32";
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, inproc.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const DWORD pathBytes = static_cast<DWORD>((dllPath.size() + 1u) * sizeof(wchar_t));
    const wchar_t threadingModel[] = L"Apartment";
    const DWORD versionBytes = static_cast<DWORD>((wcslen(kThumbnailVersion) + 1u) * sizeof(wchar_t));
    const LSTATUS pathStatus = RegSetValueExW(key, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(dllPath.c_str()), pathBytes);
    const LSTATUS threadingStatus = RegSetValueExW(key, L"ThreadingModel", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(threadingModel), sizeof(threadingModel));
    const LSTATUS versionStatus = RegSetValueExW(key, L"QiewerThumbnailVersion", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(kThumbnailVersion), versionBytes);
    RegCloseKey(key);
    return pathStatus == ERROR_SUCCESS && threadingStatus == ERROR_SUCCESS &&
        versionStatus == ERROR_SUCCESS;
}

bool WritePerUserRasterClassRegistration() {
    const std::wstring dllPath = RasterProviderDllPath();
    if (dllPath.empty() || GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    HKEY clsid = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRasterThumbnailClsidKey, 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &clsid, nullptr) != ERROR_SUCCESS) return false;
    const wchar_t description[] = L"Qiewer Raster Thumbnail Provider";
    const DWORD descriptionBytes = sizeof(description);
    const DWORD versionBytes = static_cast<DWORD>((wcslen(kRasterThumbnailVersion) + 1u) * sizeof(wchar_t));
    const LSTATUS descriptionStatus = RegSetValueExW(clsid, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(description), descriptionBytes);
    const LSTATUS versionStatus = RegSetValueExW(clsid, L"Version", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(kRasterThumbnailVersion), versionBytes);
    RegCloseKey(clsid);
    if (descriptionStatus != ERROR_SUCCESS || versionStatus != ERROR_SUCCESS) return false;

    const std::wstring inproc = std::wstring(kRasterThumbnailClsidKey) + L"\\InprocServer32";
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, inproc.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const DWORD pathBytes = static_cast<DWORD>((dllPath.size() + 1u) * sizeof(wchar_t));
    const wchar_t threadingModel[] = L"Apartment";
    const LSTATUS pathStatus = RegSetValueExW(key, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(dllPath.c_str()), pathBytes);
    const LSTATUS threadingStatus = RegSetValueExW(key, L"ThreadingModel", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(threadingModel), sizeof(threadingModel));
    RegCloseKey(key);
    return pathStatus == ERROR_SUCCESS && threadingStatus == ERROR_SUCCESS;
}

bool BackupTakeoverPathOnce(const std::wstring& extension, const wchar_t* prefix,
    const std::wstring& userPath) {
    const std::wstring backup = TakeoverBackupKeyPath(extension);
    const std::wstring hadName = std::wstring(prefix) + L"HadPrevious";
    const std::wstring handlerName = std::wstring(prefix) + L"PreviousHandler";
    DWORD ignored = 0;
    if (ReadRegistryDword(HKEY_CURRENT_USER, backup, hadName.c_str(), ignored)) return true;

    ThumbnailRegistryValue currentValue;
    const ThumbnailRegistryReadResult read = ReadRegistryRawValue(
        HKEY_CURRENT_USER, userPath, nullptr, currentValue);
    if (read == ThumbnailRegistryReadResult::Error) return false;
    std::wstring current;
    if (read == ThumbnailRegistryReadResult::Present &&
        !RegistryValueAsString(currentValue, current)) {
        // A non-string handler default is outside the takeover contract. Keep
        // it untouched rather than overwriting a value that cannot be safely
        // validated or restored by this path.
        return false;
    }
    const bool hadPrevious = read == ThumbnailRegistryReadResult::Present &&
        IsValidThumbnailHandler(current) &&
        !IsAnyQiewerThumbnailClsid(current);
    // Write the completion marker last. If the raw value write fails, the next
    // click retries the backup instead of treating a half-written record as complete.
    if (hadPrevious) {
        if (!WriteRegistryRawValue(HKEY_CURRENT_USER, backup,
                handlerName.c_str(), currentValue)) return false;
    } else if (!DeleteRegistryValue(HKEY_CURRENT_USER, backup, handlerName.c_str())) {
        return false;
    }
    return WriteRegistryDword(HKEY_CURRENT_USER, backup, hadName.c_str(),
        hadPrevious ? 1u : 0u);
}

bool RestoreLegacyTakeoverTypeOverlay(const std::wstring& extension, const wchar_t* prefix,
    const std::wstring& userPath) {
    const std::wstring backup = TakeoverBackupKeyPath(extension);
    const std::wstring capturedName = std::wstring(prefix) + L"Captured";
    const std::wstring hadName = std::wstring(prefix) + L"HadPrevious";
    const std::wstring valueName = std::wstring(prefix) + L"PreviousValue";
    DWORD captured = 0;
    if (!ReadRegistryDword(HKEY_CURRENT_USER, backup, capturedName.c_str(), captured) || captured == 0) {
        return true;
    }

    std::wstring current;
    const ThumbnailRegistryReadResult currentResult = ReadRegistryNamedStringValue(
        HKEY_CURRENT_USER, userPath, L"TypeOverlay", current);
    if (currentResult == ThumbnailRegistryReadResult::Error) return false;

    bool ok = true;
    // Old Qiewer builds coupled thumbnail takeover to TypeOverlay suppression.
    // Restore that old write only while it is still empty. Missing means already
    // removed; non-empty means Windows/user/another application now owns it.
    if (currentResult == ThumbnailRegistryReadResult::Present && current.empty()) {
        DWORD hadPrevious = 0;
        if (!ReadRegistryDword(HKEY_CURRENT_USER, backup, hadName.c_str(), hadPrevious)) return false;
        if (hadPrevious == 0) {
            ok = DeleteRegistryValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay");
        } else {
            std::wstring previous;
            if (!ReadRegistryString(HKEY_CURRENT_USER, backup, valueName.c_str(), previous)) return false;
            ok = WriteRegistryStringValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay", previous);
        }
    }

    // Overlay backup fields are migration-only now. Leave the thumbnail-handler
    // backup fields in the same key untouched for disable/uninstall restore.
    ok = DeleteRegistryValue(HKEY_CURRENT_USER, backup, capturedName.c_str()) && ok;
    ok = DeleteRegistryValue(HKEY_CURRENT_USER, backup, hadName.c_str()) && ok;
    ok = DeleteRegistryValue(HKEY_CURRENT_USER, backup, valueName.c_str()) && ok;
    return ok;
}

bool MigrateLegacyTakeoverTypeOverlay(const std::wstring& extension) {
    if (_wcsicmp(extension.c_str(), L".pdf") != 0 &&
        _wcsicmp(extension.c_str(), L".hdr") != 0) return true;
    bool ok = RestoreLegacyTakeoverTypeOverlay(extension, L"DirectTypeOverlay",
        std::wstring(L"Software\\Classes\\") + extension);
    ok = RestoreLegacyTakeoverTypeOverlay(extension, L"SystemTypeOverlay",
        std::wstring(L"Software\\Classes\\SystemFileAssociations\\") + extension) && ok;
    return ok;
}

bool ForceTakeoverPath(const std::wstring& extension, const wchar_t* prefix,
    const std::wstring& userPath, const std::wstring& expectedClsid) {
    if (!BackupTakeoverPathOnce(extension, prefix, userPath)) return false;
    return WriteRegistryDefaultValue(HKEY_CURRENT_USER, userPath, expectedClsid);
}

bool RestoreTakeoverPath(const std::wstring& extension, const wchar_t* prefix,
    const std::wstring& userPath, const std::wstring& expectedClsid) {
    std::wstring current;
    const ThumbnailRegistryReadResult currentResult = ReadRegistryDefaultValue(
        HKEY_CURRENT_USER, userPath, current);
    if (currentResult == ThumbnailRegistryReadResult::Error) return false;
    if (currentResult != ThumbnailRegistryReadResult::Present ||
        !IsSameThumbnailHandler(current, expectedClsid)) {
        // Another application has taken over after Qiewer. Never overwrite it on restore/uninstall.
        return true;
    }

    const std::wstring backup = TakeoverBackupKeyPath(extension);
    const std::wstring hadName = std::wstring(prefix) + L"HadPrevious";
    const std::wstring handlerName = std::wstring(prefix) + L"PreviousHandler";
    DWORD hadPrevious = 0;
    const bool haveBackup = ReadRegistryDword(HKEY_CURRENT_USER, backup,
        hadName.c_str(), hadPrevious);
    bool restored = false;
    if (!haveBackup || hadPrevious == 0) {
        restored = DeleteRegistryDefaultAndPruneEmptyKey(
            HKEY_CURRENT_USER, userPath, expectedClsid);
    } else {
        ThumbnailRegistryValue previousValue;
        std::wstring previous;
        if (ReadRegistryRawValue(HKEY_CURRENT_USER, backup, handlerName.c_str(), previousValue) !=
                ThumbnailRegistryReadResult::Present ||
            !RegistryValueAsString(previousValue, previous) ||
            !IsValidThumbnailHandler(previous) || IsAnyQiewerThumbnailClsid(previous)) {
            return false;
        }
        restored = WriteRegistryRawValue(HKEY_CURRENT_USER, userPath, nullptr, previousValue);
    }
    return restored;
}

bool WriteGenericImageProgIdThumbnailBindingForCurrentUser() {
    // Qiewer's own ProgIDs (Qiewer.Image, Qiewer.PSD, Qiewer.AI, Qiewer.PDF) are
    // active when the user chooses Qiewer as default viewer. Bind their Thumbnail
    // Handlers so Shell does not fall back to the generic application icon.
    bool ok = WriteRegistryDefaultValue(HKEY_CURRENT_USER,
        kUserQiewerImageProgIdThumbnailKey, kRasterThumbnailClsid);
    ok = WriteRegistryDefaultValue(HKEY_CURRENT_USER,
        kUserQiewerPsdProgIdThumbnailKey, kThumbnailClsid) && ok;
    ok = WriteRegistryDefaultValue(HKEY_CURRENT_USER,
        kUserQiewerAiProgIdThumbnailKey, kThumbnailClsid) && ok;
    ok = WriteRegistryDefaultValue(HKEY_CURRENT_USER,
        kUserQiewerPdfProgIdThumbnailKey, kThumbnailClsid) && ok;
    ok = WriteRegistryDefaultValue(HKEY_CURRENT_USER,
        kUserQiewerExrProgIdThumbnailKey, kRasterThumbnailClsid) && ok;
    ok = WriteRegistryDefaultValue(HKEY_CURRENT_USER,
        kUserQiewerHdrProgIdThumbnailKey, kRasterThumbnailClsid) && ok;
    ok = WriteRegistryDefaultValue(HKEY_CURRENT_USER,
        kUserQiewerPicProgIdThumbnailKey, kRasterThumbnailClsid) && ok;
    // Thumbnail takeover must not own the associated-application overlay. Remove
    // only empty per-user TypeOverlay values written by older Qiewer builds.
    // A later non-empty value is preserved.
    for (const wchar_t* progId : kUserQiewerProgIdsWithLegacyTypeOverlay) {
        std::wstring current;
        const ThumbnailRegistryReadResult read = ReadRegistryNamedStringValue(
            HKEY_CURRENT_USER, progId, L"TypeOverlay", current);
        if (read == ThumbnailRegistryReadResult::Error) {
            ok = false;
            continue;
        }
        if (read == ThumbnailRegistryReadResult::Present && current.empty()) {
            ok = DeleteRegistryValue(HKEY_CURRENT_USER, progId, L"TypeOverlay") && ok;
        }
    }
    return ok;
}

bool RemoveGenericImageProgIdThumbnailBindingForCurrentUserIfOwned() {
    std::wstring current;
    const ThumbnailRegistryReadResult result = ReadRegistryDefaultValue(
        HKEY_CURRENT_USER, kUserQiewerImageProgIdThumbnailKey, current);
    if (result == ThumbnailRegistryReadResult::Missing) return true;
    if (result == ThumbnailRegistryReadResult::Error) return false;
    // Remove only Qiewer's current/historical thumbnail providers or the exact
    // legacy Windows Photo reference that Qiewer itself used to install. Never
    // remove an unexpected third-party value and never alter the provider CLSID.
    if (!IsAnyQiewerThumbnailClsid(current) &&
        _wcsicmp(current.c_str(), kLegacyWindowsPhotoThumbnailClsid) != 0) return true;
    return DeleteRegistryDefaultAndPruneEmptyKey(
        HKEY_CURRENT_USER, kUserQiewerImageProgIdThumbnailKey, current);
}

bool RemovePerUserQiewerProgIdThumbnailStateIfOwned() {
    struct Binding final {
        const wchar_t* path;
        const wchar_t* expected;
    };
    constexpr std::array<Binding, 6> bindings = {{
        {kUserQiewerPsdProgIdThumbnailKey, kThumbnailClsid},
        {kUserQiewerAiProgIdThumbnailKey, kThumbnailClsid},
        {kUserQiewerPdfProgIdThumbnailKey, kThumbnailClsid},
        {kUserQiewerExrProgIdThumbnailKey, kRasterThumbnailClsid},
        {kUserQiewerHdrProgIdThumbnailKey, kRasterThumbnailClsid},
        {kUserQiewerPicProgIdThumbnailKey, kRasterThumbnailClsid},
    }};
    bool ok = true;
    for (const auto& binding : bindings) {
        std::wstring current;
        const ThumbnailRegistryReadResult read = ReadRegistryDefaultValue(
            HKEY_CURRENT_USER, binding.path, current);
        if (read == ThumbnailRegistryReadResult::Error) {
            ok = false;
            continue;
        }
        if (read == ThumbnailRegistryReadResult::Present &&
            (IsSameThumbnailHandler(current, binding.expected) || IsAnyQiewerThumbnailClsid(current))) {
            ok = DeleteRegistryDefaultAndPruneEmptyKey(
                HKEY_CURRENT_USER, binding.path, current) && ok;
        }
    }
    // Upgrade/uninstall migration: remove only the exact empty TypeOverlay value
    // written by older Qiewer builds. A later non-empty user/third-party value wins.
    for (const wchar_t* progId : kUserQiewerProgIdsWithLegacyTypeOverlay) {
        std::wstring current;
        const ThumbnailRegistryReadResult read = ReadRegistryNamedStringValue(
            HKEY_CURRENT_USER, progId, L"TypeOverlay", current);
        if (read == ThumbnailRegistryReadResult::Error) {
            ok = false;
            continue;
        }
        if (read == ThumbnailRegistryReadResult::Present && current.empty()) {
            ok = DeleteRegistryValue(HKEY_CURRENT_USER, progId, L"TypeOverlay") && ok;
        }
    }
    return ok;
}

bool GenericImageProgIdThumbnailOwned() {
    std::wstring current;
    const ThumbnailRegistryReadResult result = ReadRegistryDefaultValue(
        HKEY_CLASSES_ROOT, kQiewerImageProgIdThumbnailKey, current);
    return result == ThumbnailRegistryReadResult::Present &&
        IsSameThumbnailHandler(current, kRasterThumbnailClsid);
}

bool HasGenericImageProgIdThumbnailConflict() {
    std::wstring current;
    const ThumbnailRegistryReadResult result = ReadRegistryDefaultValue(
        HKEY_CLASSES_ROOT, kQiewerImageProgIdThumbnailKey, current);
    return result == ThumbnailRegistryReadResult::Present && !current.empty() &&
        !IsSameThumbnailHandler(current, kRasterThumbnailClsid);
}

bool ForceTakeoverExtension(const std::wstring& extension, const std::wstring& expectedClsid) {
    // Thumbnail ownership is independent from the default application. Migrate
    // old suppression first, then apply the extension-specific program-overlay
    // policy without changing UserChoice or any default ProgID.
    const bool overlayMigrated = MigrateLegacyTakeoverTypeOverlay(extension);
    const bool direct = ForceTakeoverPath(extension, L"Direct", UserDirectHandlerKeyPath(extension), expectedClsid);
    const bool system = ForceTakeoverPath(extension, L"System", UserSystemHandlerKeyPath(extension), expectedClsid);
    const bool programOverlay = SynchronizeShellTypeOverlayWithActualDefault(extension);
    return overlayMigrated && direct && system && programOverlay;
}

bool RestoreTakeoverExtension(const std::wstring& extension, const std::wstring& expectedClsid) {
    const std::wstring directPath = UserDirectHandlerKeyPath(extension);
    const std::wstring systemPath = UserSystemHandlerKeyPath(extension);
    const bool overlayMigrated = MigrateLegacyTakeoverTypeOverlay(extension);
    const bool programOverlay = RestoreActualDefaultOverlayState(extension);
    const bool direct = RestoreTakeoverPath(extension, L"Direct", directPath, expectedClsid);
    const bool system = RestoreTakeoverPath(extension, L"System", systemPath, expectedClsid);
    if (direct && system && overlayMigrated && programOverlay) {
        static constexpr const wchar_t* kTakeoverBackupValues[] = {
            L"DirectCaptured", L"DirectHadPrevious", L"DirectPreviousValue",
            L"SystemCaptured", L"SystemHadPrevious", L"SystemPreviousValue",
            L"ActualDefaultDirectCaptured", L"ActualDefaultDirectHadPrevious",
            L"ActualDefaultDirectPreviousValue", L"ActualDefaultSystemCaptured",
            L"ActualDefaultSystemHadPrevious", L"ActualDefaultSystemPreviousValue",
            L"DirectTypeOverlayCaptured", L"DirectTypeOverlayHadPrevious",
            L"DirectTypeOverlayPreviousValue", L"SystemTypeOverlayCaptured",
            L"SystemTypeOverlayHadPrevious", L"SystemTypeOverlayPreviousValue",
            L"DirectPreviousHandler", L"SystemPreviousHandler",
            kPsbPhotoshopOverlayCaptured, kPsbPhotoshopOverlayHadPrevious,
            kPsbPhotoshopOverlayPreviousRaw, kPsbPhotoshopOverlayDerivedValue,
            kQiewerObjOverlayCaptured, kQiewerObjOverlayHadPrevious,
            kQiewerObjOverlayPreviousRaw, kQiewerObjOverlayDerivedValue};
        DeleteRegistryValues(HKEY_CURRENT_USER, TakeoverBackupKeyPath(extension),
            kTakeoverBackupValues, std::size(kTakeoverBackupValues));
    }
    return direct && system && overlayMigrated && programOverlay;
}

ThumbnailTakeoverState QueryTakeoverState(const std::wstring& extension,
    const std::wstring& expectedClsid, std::wstring& observed) {
    observed.clear();
    std::wstring direct;
    std::wstring system;
    const ThumbnailRegistryReadResult directResult = ReadRegistryDefaultValue(HKEY_CLASSES_ROOT,
        EffectiveDirectHandlerKeyPath(extension), direct);
    const ThumbnailRegistryReadResult systemResult = ReadRegistryDefaultValue(HKEY_CLASSES_ROOT,
        EffectiveSystemHandlerKeyPath(extension), system);
    if (directResult == ThumbnailRegistryReadResult::Error ||
        systemResult == ThumbnailRegistryReadResult::Error) return ThumbnailTakeoverState::Missing;

    const bool directOwned = directResult == ThumbnailRegistryReadResult::Present &&
        IsSameThumbnailHandler(direct, expectedClsid);
    const bool systemOwned = systemResult == ThumbnailRegistryReadResult::Present &&
        IsSameThumbnailHandler(system, expectedClsid);
    if (directOwned && systemOwned) return ThumbnailTakeoverState::Owned;

    if (directResult == ThumbnailRegistryReadResult::Present && !directOwned &&
        IsValidThumbnailHandler(direct) && !IsAnyQiewerThumbnailClsid(direct)) {
        observed = direct;
        return ThumbnailTakeoverState::Other;
    }
    if (systemResult == ThumbnailRegistryReadResult::Present && !systemOwned &&
        IsValidThumbnailHandler(system) && !IsAnyQiewerThumbnailClsid(system)) {
        observed = system;
        return ThumbnailTakeoverState::Other;
    }
    return ThumbnailTakeoverState::Missing;
}

bool DeleteOwnedProviderClass(HKEY root, const wchar_t* classKey,
    const std::wstring& expectedDll, const wchar_t* description,
    const wchar_t* versionKey, const wchar_t* versionName, const wchar_t* version) {
    if (expectedDll.empty()) return true;
    const std::wstring inproc = std::wstring(classKey) + L"\\InprocServer32";
    std::wstring currentDll;
    const ThumbnailRegistryReadResult currentResult = ReadRegistryDefaultValue(
        root, inproc, currentDll);
    if (currentResult == ThumbnailRegistryReadResult::Error) return false;
    if (currentResult != ThumbnailRegistryReadResult::Present ||
        _wcsicmp(currentDll.c_str(), expectedDll.c_str()) != 0) {
        // A third party may have taken over this CLSID. Without the exact
        // Qiewer module still registered, leave the whole class untouched.
        return true;
    }
    bool ok = DeleteRegistryStringValueIfOwned(
        root, classKey, nullptr, description);
    ok = DeleteRegistryStringValueIfOwned(
        root, inproc, L"ThreadingModel", L"Apartment") && ok;
    ok = DeleteRegistryStringValueIfOwned(
        root, versionKey, versionName, version) && ok;
    // Keep the module default as the final owned field. The preflight above
    // prevents cleanup of a class whose module has already changed owner.
    ok = DeleteRegistryStringValueIfOwned(root, inproc, nullptr, expectedDll) && ok;
    return ok;
}

bool DeleteClass(HKEY root) {
    const auto versionKey = std::wstring(kThumbnailClsidKey) + L"\\InprocServer32";
    return DeleteOwnedProviderClass(root, kThumbnailClsidKey, ProviderDllPath(),
        L"Qiewer Thumbnail Provider", versionKey.c_str(), L"QiewerThumbnailVersion", kThumbnailVersion);
}

bool DeleteRasterClass(HKEY root) {
    return DeleteOwnedProviderClass(root, kRasterThumbnailClsidKey, RasterProviderDllPath(),
        L"Qiewer Raster Thumbnail Provider", kRasterThumbnailClsidKey, L"Version", kRasterThumbnailVersion);
}

bool IsAccessDeniedResult(HRESULT result) {
    return result == E_ACCESSDENIED ||
        result == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
}

}  // namespace

ThumbnailProviderStatus QueryThumbnailProviderStatus(bool runProviderSelfCheck) {
    ThumbnailProviderStatus status;
    const std::wstring dllPath = ProviderDllPath();
    status.dllPresent = !dllPath.empty() &&
        GetFileAttributesW(dllPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (status.dllPresent) {
        status.classRegistered = ClassRegistrationMatches(HKEY_CLASSES_ROOT, dllPath);
        status.versionMatches = status.classRegistered;
        if (runProviderSelfCheck) {
            status.providerChecked = true;
            status.providerHealthy = RunProviderSelfCheck(dllPath);
        }
    }

    const std::wstring rasterDllPath = RasterProviderDllPath();
    status.rasterDllPresent = !rasterDllPath.empty() &&
        GetFileAttributesW(rasterDllPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (status.rasterDllPresent) {
        status.rasterClassRegistered = RasterClassRegistrationMatches(
            HKEY_CLASSES_ROOT, rasterDllPath);
        status.rasterVersionMatches = status.rasterClassRegistered;
    }

    for (std::size_t index = 0; index < kManagedExtensions.size(); ++index) {
        status.takeoverStates[index] = QueryTakeoverState(kManagedExtensions[index],
            ExpectedHandlerForIndex(index), status.observedHandlers[index]);
    }
    status.psdEnabled = status.takeoverStates[0] == ThumbnailTakeoverState::Owned;
    status.psbEnabled = status.takeoverStates[1] == ThumbnailTakeoverState::Owned;
    status.aiEnabled = status.takeoverStates[2] == ThumbnailTakeoverState::Owned;
    status.pdfEnabled = status.takeoverStates[3] == ThumbnailTakeoverState::Owned;
    status.exrEnabled = status.takeoverStates[4] == ThumbnailTakeoverState::Owned;
    status.tgaEnabled = status.takeoverStates[5] == ThumbnailTakeoverState::Owned;
    status.pxrEnabled = status.takeoverStates[6] == ThumbnailTakeoverState::Owned;
    status.iffEnabled = status.takeoverStates[7] == ThumbnailTakeoverState::Owned;
    status.epsEnabled = status.takeoverStates[8] == ThumbnailTakeoverState::Owned;
    status.svgEnabled = status.takeoverStates[9] == ThumbnailTakeoverState::Owned;
    status.hdrEnabled = status.takeoverStates[10] == ThumbnailTakeoverState::Owned &&
        status.takeoverStates[11] == ThumbnailTakeoverState::Owned;
    status.genericImageProgIdThumbnailOwned = GenericImageProgIdThumbnailOwned();
    status.genericImageProgIdThumbnailConflict = HasGenericImageProgIdThumbnailConflict();
    status.jpgEnabled = status.genericImageProgIdThumbnailOwned &&
        !status.genericImageProgIdThumbnailConflict;
    for (std::size_t index = 12u; index <= 15u; ++index) {
        status.jpgEnabled = status.jpgEnabled &&
            status.takeoverStates[index] == ThumbnailTakeoverState::Owned;
    }
    status.tiffEnabled = true;
    for (std::size_t index = 16u; index <= 17u; ++index) {
        status.tiffEnabled = status.tiffEnabled &&
            status.takeoverStates[index] == ThumbnailTakeoverState::Owned;
    }
    status.gifEnabled = status.takeoverStates[18] == ThumbnailTakeoverState::Owned;
    status.allSupportedBindingCount = kAllSupportedThumbnailExtensions.size();
    for (const wchar_t* extension : kAllSupportedThumbnailExtensions) {
        std::wstring observed;
        const ThumbnailTakeoverState state = QueryTakeoverState(
            extension, ExpectedHandlerForExtension(extension), observed);
        if (state == ThumbnailTakeoverState::Owned) ++status.allSupportedOwnedCount;
        else if (state == ThumbnailTakeoverState::Other) ++status.allSupportedConflictCount;
    }
    return status;
}

bool SynchronizeThumbnailProgramOverlaysWithWindowsDefaults(
    bool refreshShell, const std::atomic<bool>* shouldCancel) {
    bool ok = true;
    bool changed = false;
    for (const wchar_t* extension : kAllSupportedThumbnailExtensions) {
        if (shouldCancel && shouldCancel->load(std::memory_order_acquire)) {
            return false;
        }
        std::wstring observed;
        if (QueryTakeoverState(extension, ExpectedHandlerForExtension(extension), observed) !=
            ThumbnailTakeoverState::Owned) {
            bool extensionChanged = false;
            ok = RestoreActualDefaultOverlayState(extension, &extensionChanged) && ok;
            changed = changed || extensionChanged;
            continue;
        }
        bool extensionChanged = false;
        ok = SynchronizeShellTypeOverlayWithActualDefault(extension, &extensionChanged) && ok;
        changed = changed || extensionChanged;
    }
    if (shouldCancel && shouldCancel->load(std::memory_order_acquire)) {
        return false;
    }
    if (changed && refreshShell) RefreshExplorerAssociationOverlays();
    return ok;
}

bool RepairPsbPhotoshopProgramOverlay(bool restoreOnly, bool refreshShell) {
    bool changed = false;
    bool ok = true;
    if (restoreOnly) {
        ok = RestorePsbPhotoshopOverlay(&changed);
    } else {
        std::wstring observed;
        const ThumbnailTakeoverState state = QueryTakeoverState(
            L".psb", ExpectedHandlerForExtension(L".psb"), observed);
        if (state == ThumbnailTakeoverState::Owned) {
            ok = SynchronizeShellTypeOverlayWithActualDefault(
                L".psb", &changed);
        } else {
            ok = RestorePsbPhotoshopOverlay(&changed);
        }
    }
    if (changed && refreshShell) RefreshExplorerAssociationOverlays();
    return ok;
}

bool RunThumbnailProviderSelfCheck() {
    return RunProviderSelfCheck(ProviderDllPath());
}

bool RegisterThumbnailProviderClass(HWND) {
    // Settings repair is intentionally thumbnail-only. Do not call the DLL's
    // DllRegisterServer here because that entry point also owns unrelated shell
    // COM classes. Keep default-app and file-icon registry state outside this path.
    return WritePerUserClassRegistration();
}

bool RetakeAllThumbnailFormats(HWND, bool refreshShell) {
    const std::wstring primaryDll = ProviderDllPath();
    const std::wstring rasterDll = RasterProviderDllPath();
    if (primaryDll.empty() || rasterDll.empty() ||
        GetFileAttributesW(primaryDll.c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(rasterDll.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    if (!ClassRegistrationMatches(HKEY_CLASSES_ROOT, primaryDll) &&
        !WritePerUserClassRegistration()) return false;
    if (!RasterClassRegistrationMatches(HKEY_CLASSES_ROOT, rasterDll) &&
        !WritePerUserRasterClassRegistration()) return false;
    // Force only Qiewer's own ProgID Thumbnail Handler. This closes the Shell
    // dispatch hole without changing the user's default application or any
    // system provider registration.
    if (!WriteGenericImageProgIdThumbnailBindingForCurrentUser()) return false;

    bool changed = true;
    for (const wchar_t* extension : kAllSupportedThumbnailExtensions) {
        changed = ForceTakeoverExtension(extension,
            ExpectedHandlerForExtension(extension)) && changed;
    }
    if (changed && refreshShell) RefreshExplorerAssociationOverlays();
    return changed;
}

bool SetThumbnailFormatEnabled(HWND, ThumbnailFormat format, bool enabled, bool refreshShell) {
    const std::size_t index = static_cast<std::size_t>(format);
    if (index >= kExtensions.size()) return false;
    const std::wstring extension = kExtensions[index];
    if (enabled) {
        const std::wstring dllPath = ProviderDllPath();
        if (dllPath.empty() || GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return false;
        }
        if (!ClassRegistrationMatches(HKEY_CLASSES_ROOT, dllPath) &&
            !WritePerUserClassRegistration()) return false;
        if (format == ThumbnailFormat::Psd || format == ThumbnailFormat::Psb) {
            if (!WriteRegistryDefaultValue(HKEY_CURRENT_USER, kUserQiewerPsdProgIdThumbnailKey, kThumbnailClsid)) return false;
        } else if (format == ThumbnailFormat::Ai) {
            if (!WriteRegistryDefaultValue(HKEY_CURRENT_USER, kUserQiewerAiProgIdThumbnailKey, kThumbnailClsid)) return false;
        } else if (format == ThumbnailFormat::Pdf) {
            if (!WriteRegistryDefaultValue(HKEY_CURRENT_USER, kUserQiewerPdfProgIdThumbnailKey, kThumbnailClsid)) return false;
        }
        const bool changed = ForceTakeoverExtension(extension, kThumbnailClsid);
        if (changed && refreshShell) RefreshExplorerAssociationOverlays();
        return changed;
    }
    return RestoreThumbnailFormat(format, refreshShell);
}

bool SetThumbnailFormatEnabled(const std::wstring& extension, bool enabled, bool refreshShell) {
    const auto found = std::find(kExtensions.begin(), kExtensions.end(), extension);
    if (found == kExtensions.end()) return false;
    const ThumbnailFormat format = static_cast<ThumbnailFormat>(
        std::distance(kExtensions.begin(), found));
    return SetThumbnailFormatEnabled(nullptr, format, enabled, refreshShell);
}

bool RestoreThumbnailFormat(ThumbnailFormat format, bool refreshShell) {
    const std::size_t index = static_cast<std::size_t>(format);
    if (index >= kExtensions.size()) return false;
    const std::wstring extension = kExtensions[index];
    const bool takeoverRestored = RestoreTakeoverExtension(extension, kThumbnailClsid);
    WindowsThumbnailHandlerRegistryBackend backend;
    const bool legacyRestored = RestoreThumbnailHandler(backend, extension, kThumbnailClsid);
    const bool restored = takeoverRestored && legacyRestored;
    if (restored && refreshShell) RefreshExplorerAssociationOverlays();
    return restored;
}

bool RestoreThumbnailFormat(const std::wstring& extension, bool refreshShell) {
    const auto found = std::find(kExtensions.begin(), kExtensions.end(), extension);
    if (found == kExtensions.end()) return false;
    return RestoreThumbnailFormat(static_cast<ThumbnailFormat>(
        std::distance(kExtensions.begin(), found)), refreshShell);
}

bool RestoreAllThumbnailFormats(bool refreshShell) {
    bool restored = true;
    for (const wchar_t* extension : kAllSupportedThumbnailExtensions) {
        restored = RestoreTakeoverExtension(extension,
            ExpectedHandlerForExtension(extension)) && restored;
    }
    for (const wchar_t* extension : kRetiredThumbnailExtensions) {
        restored = RestoreTakeoverExtension(extension, kRasterThumbnailClsid) && restored;
    }
    // Migrate/clean the pre-4.5.76 single-path backups for PSD/PSB/AI as well.
    WindowsThumbnailHandlerRegistryBackend backend;
    for (const wchar_t* extension : kExtensions) {
        restored = RestoreThumbnailHandler(backend, extension, kThumbnailClsid) && restored;
    }
    restored = RemoveGenericImageProgIdThumbnailBindingForCurrentUserIfOwned() && restored;
    restored = RemovePerUserQiewerProgIdThumbnailStateIfOwned() && restored;
    if (restored && refreshShell) RefreshExplorerAssociationOverlays();
    return restored;
}

std::wstring GetEffectiveThumbnailHandler(ThumbnailFormat format) {
    const std::size_t index = static_cast<std::size_t>(format);
    if (index >= kExtensions.size()) return {};
    return GetEffectiveThumbnailHandler(kExtensions[index]);
}

std::wstring GetEffectiveThumbnailHandler(const std::wstring& extension) {
    const auto found = std::find_if(kAllSupportedThumbnailExtensions.begin(),
        kAllSupportedThumbnailExtensions.end(), [&](const wchar_t* item) {
            return _wcsicmp(extension.c_str(), item) == 0;
        });
    if (found == kAllSupportedThumbnailExtensions.end()) return {};
    std::wstring value;
    if (ReadRegistryDefaultValue(HKEY_CLASSES_ROOT,
            EffectiveSystemHandlerKeyPath(extension), value) != ThumbnailRegistryReadResult::Present) {
        return {};
    }
    return value;
}

bool UnregisterThumbnailProvider(HWND) {
    const std::wstring dllPath = ProviderDllPath();
    const bool machineClassRegistered = !dllPath.empty() &&
        ClassRegistrationMatches(HKEY_LOCAL_MACHINE, dllPath);
    if (!RestoreAllThumbnailFormats()) {
        OutputDebugStringW(L"Qiewer thumbnail restore failed; refusing COM removal\n");
        return false;
    }
    const HRESULT dllResult = CallDllRegistration("DllUnregisterServer");
    const bool userRemoved = DeleteClass(HKEY_CURRENT_USER);
    const bool rasterUserRemoved = DeleteRasterClass(HKEY_CURRENT_USER);
    RefreshThumbnailCache();
    // A per-user fallback registration is valid when HKLM is not writable.
    // The DLL unregister entry point can still report ACCESS_DENIED for that
    // untouched machine hive; only accept that result when no matching HKLM
    // registration existed before the cleanup.
    const bool machineRemoved = SUCCEEDED(dllResult) ||
        (IsAccessDeniedResult(dllResult) && !machineClassRegistered);
    return machineRemoved && userRemoved && rasterUserRemoved;
}

void RefreshThumbnailCache() {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

namespace {

struct ExplorerFolderView final {
    std::wstring folder;
    int iconSize = 0;
};

int ExplorerIconSize(IWebBrowser2* browser) {
    if (!browser) return 0;
    IServiceProvider* services = nullptr;
    if (FAILED(browser->QueryInterface(IID_PPV_ARGS(&services))) || !services) return 0;
    IShellBrowser* shellBrowser = nullptr;
    HRESULT result = services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser));
    services->Release();
    if (FAILED(result) || !shellBrowser) return 0;
    IShellView* shellView = nullptr;
    result = shellBrowser->QueryActiveShellView(&shellView);
    shellBrowser->Release();
    if (FAILED(result) || !shellView) return 0;
    IFolderView2* folderView = nullptr;
    result = shellView->QueryInterface(IID_PPV_ARGS(&folderView));
    shellView->Release();
    if (FAILED(result) || !folderView) return 0;
    FOLDERVIEWMODE mode = FVM_AUTO;
    int iconSize = 0;
    result = folderView->GetViewModeAndIconSize(&mode, &iconSize);
    folderView->Release();
    if (FAILED(result) || iconSize <= 0 || iconSize > 4096) return 0;
    return iconSize;
}

bool IsQiewerManagedThumbnailExtension(const std::wstring& extension) {
    return std::find_if(kAllSupportedThumbnailExtensions.begin(),
        kAllSupportedThumbnailExtensions.end(), [&](const wchar_t* item) {
            return _wcsicmp(extension.c_str(), item) == 0;
        }) != kAllSupportedThumbnailExtensions.end();
}

bool RefreshOpenExplorerThumbnails(bool badgeFormatsOnly, bool forceExtraction = true) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = SUCCEEDED(apartment);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;

    IThumbnailCache* cache = nullptr;
    IShellWindows* windows = nullptr;
    HRESULT result = S_OK;
    if (forceExtraction) {
        result = CoCreateInstance(CLSID_LocalThumbnailCache, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&cache));
    }
    if (SUCCEEDED(result)) {
        result = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
            IID_PPV_ARGS(&windows));
    }
    if (FAILED(result) || (forceExtraction && !cache) || !windows) {
        if (windows) windows->Release();
        if (cache) cache->Release();
        if (uninitialize) CoUninitialize();
        return false;
    }

    std::vector<ExplorerFolderView> folders;
    long count = 0;
    windows->get_Count(&count);
    for (long index = 0; index < count; ++index) {
        VARIANT itemIndex{};
        VariantInit(&itemIndex);
        itemIndex.vt = VT_I4;
        itemIndex.lVal = index;
        IDispatch* dispatch = nullptr;
        if (FAILED(windows->Item(itemIndex, &dispatch)) || !dispatch) continue;
        IWebBrowser2* browser = nullptr;
        if (SUCCEEDED(dispatch->QueryInterface(IID_PPV_ARGS(&browser))) && browser) {
            BSTR locationUrl = nullptr;
            if (SUCCEEDED(browser->get_LocationURL(&locationUrl)) && locationUrl) {
                DWORD length = 32768u;
                std::wstring folder(length, L'\0');
                if (SUCCEEDED(PathCreateFromUrlW(locationUrl, folder.data(), &length, 0))) {
                    folder.resize(length);
                    if (!folder.empty()) {
                        const int iconSize = ExplorerIconSize(browser);
                        const auto duplicate = std::find_if(folders.begin(), folders.end(),
                            [&](const ExplorerFolderView& existing) {
                                return _wcsicmp(existing.folder.c_str(), folder.c_str()) == 0 &&
                                    existing.iconSize == iconSize;
                            });
                        if (duplicate == folders.end()) folders.push_back({std::move(folder), iconSize});
                    }
                }
                SysFreeString(locationUrl);
            }
            browser->Release();
        }
        dispatch->Release();
    }

    PWSTR desktopPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktopPath)) && desktopPath) {
        std::wstring desktopFolder(desktopPath);
        CoTaskMemFree(desktopPath);
        if (!desktopFolder.empty()) {
            int desktopIconSize = 0;
            VARIANT vEmpty{};
            VariantInit(&vEmpty);
            long desktopHwnd = 0;
            IDispatch* desktopDispatch = nullptr;
            if (SUCCEEDED(windows->FindWindowSW(&vEmpty, &vEmpty, SWC_DESKTOP, &desktopHwnd,
                    SWFO_NEEDDISPATCH, &desktopDispatch)) && desktopDispatch) {
                IWebBrowser2* desktopBrowser = nullptr;
                if (SUCCEEDED(desktopDispatch->QueryInterface(IID_PPV_ARGS(&desktopBrowser))) && desktopBrowser) {
                    desktopIconSize = ExplorerIconSize(desktopBrowser);
                    desktopBrowser->Release();
                }
                desktopDispatch->Release();
            }
            if (desktopIconSize <= 0) {
                DWORD regIconSize = 0;
                DWORD sizeBytes = sizeof(regIconSize);
                if (RegGetValueW(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\Shell\\Bags\\1\\Desktop",
                        L"IconSize", RRF_RT_REG_DWORD, nullptr, &regIconSize, &sizeBytes) == ERROR_SUCCESS &&
                    regIconSize > 0 && regIconSize <= 4096) {
                    desktopIconSize = static_cast<int>(regIconSize);
                }
            }
            if (desktopIconSize <= 0) {
                desktopIconSize = 48;
            }
            const auto duplicate = std::find_if(folders.begin(), folders.end(),
                [&](const ExplorerFolderView& existing) {
                    return _wcsicmp(existing.folder.c_str(), desktopFolder.c_str()) == 0;
                });
            if (duplicate == folders.end()) {
                folders.push_back({std::move(desktopFolder), desktopIconSize});
            } else if (desktopIconSize > 0 && duplicate->iconSize <= 0) {
                duplicate->iconSize = desktopIconSize;
            }
        }
    }

    bool refreshedAny = false;
    for (const auto& folderView : folders) {
        std::error_code error;
        std::size_t visited = 0u;
        for (std::filesystem::directory_iterator it(folderView.folder,
                 std::filesystem::directory_options::skip_permission_denied, error), end;
             !error && it != end && visited < 4096u; it.increment(error), ++visited) {
            if (!it->is_regular_file(error)) continue;
            std::wstring extension = it->path().extension().wstring();
            std::transform(extension.begin(), extension.end(), extension.begin(), towlower);
            if (badgeFormatsOnly) {
                if (!thumbnail_badge_policy::ParticipatesInBadgeRefresh(extension)) continue;
            } else if (!IsQiewerManagedThumbnailExtension(extension)) {
                continue;
            }

            const std::wstring path = it->path().wstring();
            // Never manufacture a guessed-size cache entry. If Explorer exposes
            // the current view's icon size, force exactly that bucket; otherwise
            // only invalidate the visible item and let Explorer request the size
            // appropriate for its own view/DPI.
            bool extracted = false;
            if (forceExtraction && folderView.iconSize > 0 && cache) {
                IShellItem* shellItem = nullptr;
                if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr,
                        IID_PPV_ARGS(&shellItem))) && shellItem) {
                    ISharedBitmap* bitmap = nullptr;
                    WTS_CACHEFLAGS cacheFlags{};
                    WTS_THUMBNAILID thumbnailId{};
                    const HRESULT thumbnailResult = cache->GetThumbnail(shellItem,
                        static_cast<UINT>(folderView.iconSize),
                        static_cast<WTS_FLAGS>(WTS_FORCEEXTRACTION | WTS_SCALETOREQUESTEDSIZE),
                        &bitmap, &cacheFlags, &thumbnailId);
                    if (bitmap) bitmap->Release();
                    shellItem->Release();
                    extracted = SUCCEEDED(thumbnailResult);
                }
            }
            SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT,
                path.c_str(), nullptr);
            refreshedAny = extracted || refreshedAny || folderView.iconSize == 0 || !forceExtraction;
        }
    }

    windows->Release();
    if (cache) cache->Release();
    if (uninitialize) CoUninitialize();
    return refreshedAny || folders.empty();
}

}  // namespace

bool RefreshOpenExplorerManagedThumbnails() {
    return RefreshOpenExplorerThumbnails(false);
}

bool RefreshOpenExplorerBadgeThumbnails() {
    return RefreshOpenExplorerThumbnails(true);
}

bool RefreshExplorerAssociationOverlays() {
    // Default-app/TypeOverlay changes belong to Shell association/icon state, not
    // thumbnail pixels. Notify associations, then invalidate managed files only
    // in Explorer folders that are currently open without forcing thumbnail extraction.
    RefreshThumbnailCache();
    return RefreshOpenExplorerThumbnails(false, false);
}

std::wstring ThumbnailProviderStatusText(const ThumbnailProviderStatus& status) {
    return L"缩略图：" + std::to_wstring(status.allSupportedOwnedCount) + L"/" +
        std::to_wstring(status.allSupportedBindingCount) + L" 个支持扩展已由 Qiewer 接管";
}

std::wstring ThumbnailProviderDetailText(const ThumbnailProviderStatus& status) {
    struct SupportedLegacyStatusEntry final { std::size_t index; const wchar_t* name; };
    static constexpr std::array<SupportedLegacyStatusEntry, 7u> names = {{
        {0u, L"PSD"}, {1u, L"PSB"}, {2u, L"AI"}, {3u, L"PDF"},
        {4u, L"EXR"}, {5u, L"TGA"}, {9u, L"SVG"}}};
    std::wstring detail;
    if (!status.dllPresent || !status.classRegistered || !status.versionMatches) {
        detail += L"主缩略图组件未就绪";
    }
    if (!status.rasterDllPresent || !status.rasterClassRegistered || !status.rasterVersionMatches) {
        if (!detail.empty()) detail += L"    ";
        detail += L"扩展缩略图组件未就绪";
    }
    for (const auto& entry : names) {
        if (status.takeoverStates[entry.index] == ThumbnailTakeoverState::Owned) continue;
        if (!detail.empty()) detail += L"    ";
        detail += entry.name;
        detail += status.takeoverStates[entry.index] == ThumbnailTakeoverState::Other
            ? L"：被其他程序覆盖" : L"：未接管";
    }
    if (!status.hdrEnabled) {
        const bool coveredByOther = status.takeoverStates[10] == ThumbnailTakeoverState::Other ||
            status.takeoverStates[11] == ThumbnailTakeoverState::Other;
        if (!detail.empty()) detail += L"    ";
        detail += coveredByOther ? L"HDR/PIC：被其他程序覆盖" : L"HDR/PIC：未接管";
    }
    if (!status.jpgEnabled) {
        bool jpgCoveredByOther = false;
        for (std::size_t index = 12u; index <= 15u; ++index) {
            if (status.takeoverStates[index] == ThumbnailTakeoverState::Other) {
                jpgCoveredByOther = true;
                break;
            }
        }
        if (!detail.empty()) detail += L"    ";
        if (status.genericImageProgIdThumbnailConflict) {
            detail += L"JPG：Qiewer.Image 公共缩略图 Handler 冲突";
        } else if (!status.genericImageProgIdThumbnailOwned) {
            detail += L"JPG：Qiewer.Image 公共缩略图 Handler 未接管";
        } else {
            detail += jpgCoveredByOther ? L"JPG：被其他程序覆盖" : L"JPG：未接管";
        }
    }
    if (!status.tiffEnabled) {
        bool tiffCoveredByOther = false;
        for (std::size_t index = 16u; index <= 17u; ++index) {
            if (status.takeoverStates[index] == ThumbnailTakeoverState::Other) {
                tiffCoveredByOther = true;
                break;
            }
        }
        if (!detail.empty()) detail += L"    ";
        detail += tiffCoveredByOther ? L"TIFF：被其他程序覆盖" : L"TIFF：未接管";
    }
    if (!status.gifEnabled) {
        if (!detail.empty()) detail += L"    ";
        detail += status.takeoverStates[18] == ThumbnailTakeoverState::Other
            ? L"GIF：被其他程序覆盖" : L"GIF：未接管";
    }
    if (status.allSupportedOwnedCount < status.allSupportedBindingCount) {
        if (!detail.empty()) detail += L"    ";
        detail += L"全部支持扩展：" + std::to_wstring(status.allSupportedOwnedCount) + L"/" +
            std::to_wstring(status.allSupportedBindingCount) + L" 已接管";
        if (status.allSupportedConflictCount > 0u) {
            detail += L"（" + std::to_wstring(status.allSupportedConflictCount) + L" 个被其他程序覆盖）";
        }
    }
    return detail;
}

}  // namespace fasticc
