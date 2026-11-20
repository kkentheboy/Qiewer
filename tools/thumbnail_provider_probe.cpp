#include "thumbnail_registration.h"

#include "thumbnail_badge.h"
#include "thumbnail_badge_policy.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <winioctl.h>
#include <wincodec.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <tuple>
#include <thread>
#include <utility>
#include <vector>

#if defined(_MSC_VER) && defined(QIEWER_DEBUG_HEAP)
#include <crtdbg.h>
#endif

namespace {

constexpr CLSID kProbeThumbnailClsid = {
    0xACC2EEBE, 0x219F, 0x4BD4,
    {0x87, 0x1C, 0xB2, 0xF5, 0x7A, 0xEB, 0x2B, 0x61}};
constexpr CLSID kProbeIconClsid = {
    0x9D35BC11, 0xE109, 0x43B2,
    {0xA2, 0x12, 0xDB, 0xB3, 0x38, 0x46, 0xFE, 0x16}};
constexpr CLSID kProbeModelThumbnailClsid = {
    0x6A6A0C84, 0xD721, 0x4A43,
    {0xB3, 0xDA, 0x41, 0x2F, 0x7A, 0x54, 0x9D, 0xB2}};
constexpr CLSID kProbeFormatConversionDropClsid = {
    0x4B109C7B, 0xE95F, 0x4C82,
    {0x94, 0x05, 0x65, 0xEB, 0x6D, 0xBD, 0x64, 0xC1}};
constexpr CLSID kProbeExportImageDropClsid = {
    0x7E3B5D92, 0x4C18, 0x4A65,
    {0xB3, 0xE1, 0x9F, 0x42, 0xD8, 0xC1, 0x05, 0xA3}};
constexpr CLSID kProbeRasterThumbnailClsid = {
    0x754a66fe, 0xd13e, 0x445b, {0xba, 0x7e, 0x57, 0x90, 0x86, 0xff, 0x28, 0x2b}};

using GetClassObjectFunction = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
using CanUnloadFunction = HRESULT(STDAPICALLTYPE*)();

std::filesystem::path ProviderDllPath() {
    std::array<wchar_t, 32768> buffer{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
        static_cast<DWORD>(buffer.size()));
    if (length == 0u || length >= buffer.size()) return {};
    return std::filesystem::path(buffer.data(), buffer.data() + length).parent_path() /
        L"QiewerThumbnail.dll";
}

class DirectProviderHost {
public:
    bool Load() {
        if (module_) {
            loadResult_ = S_OK;
            return true;
        }
        dllPath_ = ProviderDllPath();
        if (dllPath_.empty()) {
            const DWORD error = GetLastError();
            loadResult_ = error != ERROR_SUCCESS ? HRESULT_FROM_WIN32(error) : E_FAIL;
            return false;
        }
        module_ = LoadLibraryW(dllPath_.c_str());
        if (!module_) {
            const DWORD error = GetLastError();
            loadResult_ = error != ERROR_SUCCESS ? HRESULT_FROM_WIN32(error) : E_FAIL;
            return false;
        }
        SetLastError(ERROR_SUCCESS);
        getClassObject_ = reinterpret_cast<GetClassObjectFunction>(
            GetProcAddress(module_, "DllGetClassObject"));
        const DWORD classFactoryError = GetLastError();
        SetLastError(ERROR_SUCCESS);
        canUnload_ = reinterpret_cast<CanUnloadFunction>(
            GetProcAddress(module_, "DllCanUnloadNow"));
        const DWORD canUnloadError = GetLastError();
        if (!getClassObject_ || !canUnload_) {
            const DWORD error = !getClassObject_ ? classFactoryError : canUnloadError;
            loadResult_ = HRESULT_FROM_WIN32(
                error != ERROR_SUCCESS ? error : ERROR_PROC_NOT_FOUND);
            FreeLibrary(module_);
            module_ = nullptr;
            getClassObject_ = nullptr;
            canUnload_ = nullptr;
            return false;
        }
        loadResult_ = S_OK;
        return true;
    }

    HRESULT CreateProvider(IThumbnailProvider** provider) const {
        if (!provider) return E_POINTER;
        *provider = nullptr;
        if (!getClassObject_) return E_UNEXPECTED;
        IClassFactory* factory = nullptr;
        const HRESULT factoryResult = getClassObject_(kProbeThumbnailClsid, IID_IClassFactory,
            reinterpret_cast<void**>(&factory));
        if (FAILED(factoryResult) || !factory) return FAILED(factoryResult) ? factoryResult : E_FAIL;
        const HRESULT result = factory->CreateInstance(nullptr, IID_IThumbnailProvider,
            reinterpret_cast<void**>(provider));
        factory->Release();
        return result;
    }

    HRESULT CreateModelProvider(IThumbnailProvider** provider) const {
        if (!provider) return E_POINTER;
        *provider = nullptr;
        if (!getClassObject_) return E_UNEXPECTED;
        IClassFactory* factory = nullptr;
        const HRESULT factoryResult = getClassObject_(kProbeModelThumbnailClsid, IID_IClassFactory,
            reinterpret_cast<void**>(&factory));
        if (FAILED(factoryResult) || !factory) return FAILED(factoryResult) ? factoryResult : E_FAIL;
        const HRESULT result = factory->CreateInstance(nullptr, IID_IThumbnailProvider,
            reinterpret_cast<void**>(provider));
        factory->Release();
        return result;
    }

    HRESULT CreateIconHandler(IExtractIconW** handler) const {
        if (!handler) return E_POINTER;
        *handler = nullptr;
        if (!getClassObject_) return E_UNEXPECTED;
        IClassFactory* factory = nullptr;
        const HRESULT factoryResult = getClassObject_(kProbeIconClsid, IID_IClassFactory,
            reinterpret_cast<void**>(&factory));
        if (FAILED(factoryResult) || !factory) return FAILED(factoryResult) ? factoryResult : E_FAIL;
        const HRESULT result = factory->CreateInstance(nullptr, IID_IExtractIconW,
            reinterpret_cast<void**>(handler));
        factory->Release();
        return result;
    }

    HRESULT CreateFormatConversionDropTarget(IDropTarget** target) const {
        return CreateDropTargetForClsid(kProbeFormatConversionDropClsid, target);
    }

    HRESULT CreateExportImageDropTarget(IDropTarget** target) const {
        return CreateDropTargetForClsid(kProbeExportImageDropClsid, target);
    }

    HRESULT CreateDropTargetForClsid(const CLSID& clsid, IDropTarget** target) const {
        if (!target) return E_POINTER;
        *target = nullptr;
        if (!getClassObject_) return E_UNEXPECTED;
        IClassFactory* factory = nullptr;
        const HRESULT factoryResult = getClassObject_(clsid,
            IID_IClassFactory, reinterpret_cast<void**>(&factory));
        if (FAILED(factoryResult) || !factory) return FAILED(factoryResult) ? factoryResult : E_FAIL;
        const HRESULT result = factory->CreateInstance(nullptr, IID_IDropTarget,
            reinterpret_cast<void**>(target));
        factory->Release();
        return result;
    }

    HRESULT CanUnload() const noexcept {
        return canUnload_ ? canUnload_() : E_UNEXPECTED;
    }

    const std::filesystem::path& DllPath() const noexcept { return dllPath_; }
    HRESULT LoadResult() const noexcept { return loadResult_; }
    HRESULT UnloadResult() const noexcept { return unloadResult_; }

    GetClassObjectFunction GetClassObject() const noexcept { return getClassObject_; }
    CanUnloadFunction CanUnloadFunctionPointer() const noexcept { return canUnload_; }

    bool Unload() {
        if (!module_) {
            unloadResult_ = S_OK;
            return true;
        }
        if (!canUnload_) {
            unloadResult_ = E_NOINTERFACE;
            return false;
        }
        unloadResult_ = canUnload_();
        if (unloadResult_ != S_OK) return false;
        const BOOL unloaded = FreeLibrary(module_);
        if (!unloaded) {
            const DWORD error = GetLastError();
            unloadResult_ = error != ERROR_SUCCESS ? HRESULT_FROM_WIN32(error) : E_FAIL;
            return false;
        }
        module_ = nullptr;
        getClassObject_ = nullptr;
        canUnload_ = nullptr;
        unloadResult_ = S_OK;
        return true;
    }

private:
    std::filesystem::path dllPath_;
    HMODULE module_ = nullptr;
    GetClassObjectFunction getClassObject_ = nullptr;
    CanUnloadFunction canUnload_ = nullptr;
    HRESULT loadResult_ = E_UNEXPECTED;
    HRESULT unloadResult_ = E_UNEXPECTED;
};

const DirectProviderHost* gDirectProviderHost = nullptr;

void EnableProcessHeapDiagnostics() noexcept {
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0u);
#if defined(_MSC_VER) && defined(QIEWER_DEBUG_HEAP)
    const int flags = _CrtSetDbgFlag(_CRTDBG_REPORT_FLAG);
    _CrtSetDbgFlag(flags | _CRTDBG_ALLOC_MEM_DF | _CRTDBG_CHECK_ALWAYS_DF);
#endif
}

bool CheckProcessHeap() noexcept {
#if defined(_MSC_VER) && defined(QIEWER_DEBUG_HEAP)
    return _CrtCheckMemory() != FALSE;
#else
    return true;
#endif
}

void U16(std::vector<BYTE>& output, std::uint16_t value) {
    output.push_back(static_cast<BYTE>(value >> 8u));
    output.push_back(static_cast<BYTE>(value));
}

void U32(std::vector<BYTE>& output, std::uint32_t value) {
    output.push_back(static_cast<BYTE>(value >> 24u));
    output.push_back(static_cast<BYTE>(value >> 16u));
    output.push_back(static_cast<BYTE>(value >> 8u));
    output.push_back(static_cast<BYTE>(value));
}

std::uint16_t PsdAlphaChannel(std::uint16_t colorMode) noexcept {
    if (colorMode == 1u) return 1u;
    if (colorMode == 3u) return 3u;
    if (colorMode == 4u) return 4u;
    return 0u;
}

void U64(std::vector<BYTE>& output, std::uint64_t value) {
    U32(output, static_cast<std::uint32_t>(value >> 32u));
    U32(output, static_cast<std::uint32_t>(value));
}

std::vector<BYTE> PsdPrefix(std::uint16_t version, std::uint16_t channels,
    std::uint32_t width, std::uint32_t height, std::uint16_t depth, std::uint16_t colorMode,
    std::uint16_t compression) {
    std::vector<BYTE> output{'8', 'B', 'P', 'S'};
    U16(output, version);
    output.insert(output.end(), 6u, 0u);
    U16(output, channels);
    U32(output, height);
    U32(output, width);
    U16(output, depth);
    U16(output, colorMode);
    U32(output, 0u);
    U32(output, 0u);
    if (version == 1u) U32(output, 0u);
    else U64(output, 0u);
    U16(output, compression);
    return output;
}

std::vector<BYTE> TestRow(std::uint32_t width, std::uint16_t depth, std::uint16_t channel,
    std::uint32_t y, bool alpha) {
    const std::size_t bytesPerSample = depth == 16u ? 2u : 1u;
    std::vector<BYTE> row(static_cast<std::size_t>(width) * bytesPerSample, 0u);
    for (std::uint32_t x = 0; x < width; ++x) {
        BYTE value = alpha ? 128u : static_cast<BYTE>((x * 29u + y * 17u + channel * 53u) & 255u);
        if (depth == 16u) row[static_cast<std::size_t>(x) * 2u] = value;
        else row[x] = value;
    }
    return row;
}

BYTE PsdPatternValue(std::uint32_t x, std::uint32_t y, std::uint16_t channel) noexcept {
    return static_cast<BYTE>((x * 29u + y * 17u + channel * 53u) & 255u);
}

BYTE PremultiplyByte(BYTE value, BYTE alpha) noexcept {
    return static_cast<BYTE>((static_cast<unsigned>(value) * alpha + 127u) / 255u);
}

std::uint32_t ProbeSourceIndex(UINT targetIndex, std::uint32_t sourceLength,
    UINT targetLength) noexcept {
    const std::uint64_t numerator =
        (static_cast<std::uint64_t>(targetIndex) * 2u + 1u) * sourceLength;
    const std::uint32_t index = static_cast<std::uint32_t>(numerator /
        (static_cast<std::uint64_t>(targetLength) * 2u));
    return std::min(sourceLength - 1u, index);
}

std::array<BYTE, 4> ExpectedRgbPbgra(std::uint32_t x, std::uint32_t y,
    BYTE alpha) noexcept {
    const BYTE red = PsdPatternValue(x, y, 0u);
    const BYTE green = PsdPatternValue(x, y, 1u);
    const BYTE blue = PsdPatternValue(x, y, 2u);
    return {{PremultiplyByte(blue, alpha), PremultiplyByte(green, alpha),
        PremultiplyByte(red, alpha), alpha}};
}

std::array<BYTE, 4> ExpectedGrayPbgra(std::uint32_t x, std::uint32_t y,
    BYTE alpha) noexcept {
    const BYTE gray = PremultiplyByte(PsdPatternValue(x, y, 0u), alpha);
    return {{gray, gray, gray, alpha}};
}

std::array<BYTE, 4> ExpectedCmykPbgra(std::uint32_t x, std::uint32_t y,
    BYTE alpha) noexcept {
    const UINT cyan = PsdPatternValue(x, y, 0u);
    const UINT magenta = PsdPatternValue(x, y, 1u);
    const UINT yellow = PsdPatternValue(x, y, 2u);
    const UINT black = PsdPatternValue(x, y, 3u);
    const BYTE red = static_cast<BYTE>((cyan * black + 127u) / 255u);
    const BYTE green = static_cast<BYTE>((magenta * black + 127u) / 255u);
    const BYTE blue = static_cast<BYTE>((yellow * black + 127u) / 255u);
    return {{PremultiplyByte(blue, alpha), PremultiplyByte(green, alpha),
        PremultiplyByte(red, alpha), alpha}};
}

std::uint32_t Adler32(const std::vector<BYTE>& bytes) {
    constexpr std::uint32_t mod = 65521u;
    std::uint32_t a = 1u;
    std::uint32_t b = 0u;
    for (BYTE value : bytes) {
        a = (a + value) % mod;
        b = (b + a) % mod;
    }
    return (b << 16u) | a;
}

std::vector<BYTE> ZlibStored(const std::vector<BYTE>& input) {
    std::vector<BYTE> output{0x78u, 0x01u};
    std::size_t offset = 0u;
    if (input.empty()) {
        output.push_back(0x01u);
        output.insert(output.end(), {0u, 0u, 0xFFu, 0xFFu});
    }
    while (offset < input.size()) {
        const std::size_t count = std::min<std::size_t>(65535u, input.size() - offset);
        const bool final = offset + count == input.size();
        output.push_back(final ? 0x01u : 0x00u);
        const std::uint16_t length = static_cast<std::uint16_t>(count);
        const std::uint16_t inverse = static_cast<std::uint16_t>(~length);
        output.push_back(static_cast<BYTE>(length));
        output.push_back(static_cast<BYTE>(length >> 8u));
        output.push_back(static_cast<BYTE>(inverse));
        output.push_back(static_cast<BYTE>(inverse >> 8u));
        output.insert(output.end(), input.begin() + static_cast<std::ptrdiff_t>(offset),
            input.begin() + static_cast<std::ptrdiff_t>(offset + count));
        offset += count;
    }
    const std::uint32_t checksum = Adler32(input);
    output.push_back(static_cast<BYTE>(checksum >> 24u));
    output.push_back(static_cast<BYTE>(checksum >> 16u));
    output.push_back(static_cast<BYTE>(checksum >> 8u));
    output.push_back(static_cast<BYTE>(checksum));
    return output;
}

void WriteDeflateBits(std::vector<BYTE>& output, std::size_t& bitPosition,
    std::uint32_t value, unsigned count) {
    for (unsigned index = 0u; index < count; ++index) {
        if ((bitPosition & 7u) == 0u) output.push_back(0u);
        if ((value >> index) & 1u) output.back() |= static_cast<BYTE>(1u << (bitPosition & 7u));
        ++bitPosition;
    }
}

std::vector<BYTE> ZlibFixed(const std::vector<BYTE>& input) {
    std::vector<std::uint8_t> lengths(288u, 0u);
    for (std::size_t index = 0u; index <= 143u; ++index) lengths[index] = 8u;
    for (std::size_t index = 144u; index <= 255u; ++index) lengths[index] = 9u;
    for (std::size_t index = 256u; index <= 279u; ++index) lengths[index] = 7u;
    for (std::size_t index = 280u; index < lengths.size(); ++index) lengths[index] = 8u;
    std::array<std::uint16_t, 16u> counts{};
    for (std::uint8_t length : lengths) ++counts[length];
    std::array<std::uint16_t, 16u> next{};
    std::uint32_t code = 0u;
    for (unsigned length = 1u; length <= 15u; ++length) {
        code = (code + counts[length - 1u]) << 1u;
        next[length] = static_cast<std::uint16_t>(code);
    }
    std::array<std::uint16_t, 288u> codes{};
    for (std::size_t symbol = 0u; symbol < lengths.size(); ++symbol) {
        codes[symbol] = next[lengths[symbol]]++;
    }
    std::vector<BYTE> output{0x78u, 0x01u};
    std::size_t bitPosition = 16u;
    WriteDeflateBits(output, bitPosition, 1u, 1u);
    WriteDeflateBits(output, bitPosition, 1u, 2u);
    for (BYTE value : input) WriteDeflateBits(output, bitPosition, codes[value], lengths[value]);
    WriteDeflateBits(output, bitPosition, codes[256u], lengths[256u]);
    while ((bitPosition & 7u) != 0u) WriteDeflateBits(output, bitPosition, 0u, 1u);
    const std::uint32_t checksum = Adler32(input);
    output.push_back(static_cast<BYTE>(checksum >> 24u));
    output.push_back(static_cast<BYTE>(checksum >> 16u));
    output.push_back(static_cast<BYTE>(checksum >> 8u));
    output.push_back(static_cast<BYTE>(checksum));
    return output;
}

std::vector<BYTE> ZipImageData(std::uint32_t width, std::uint32_t height,
    std::uint16_t depth, std::uint16_t channels, bool alpha, bool prediction, bool fixed) {
    std::vector<BYTE> image;
    const std::size_t bytesPerSample = depth == 16u ? 2u : 1u;
    image.reserve(static_cast<std::size_t>(width) * height * channels * bytesPerSample);
    for (std::uint16_t channel = 0u; channel < channels; ++channel) {
        for (std::uint32_t y = 0u; y < height; ++y) {
            std::vector<BYTE> row = TestRow(width, depth, channel, y,
                alpha && channel == (channels == 5u ? 4u : 3u));
            if (prediction) {
                if (depth == 8u) {
                    for (std::size_t x = row.size(); x-- > 1u;) {
                        row[x] = static_cast<BYTE>(row[x] - row[x - 1u]);
                    }
                } else {
                    for (std::size_t x = row.size(); x > 2u; x -= 2u) {
                        const std::size_t index = x - 2u;
                        const std::uint16_t current = static_cast<std::uint16_t>(
                            (static_cast<std::uint16_t>(row[index]) << 8u) | row[index + 1u]);
                        const std::uint16_t previous = index == 0u ? 0u : static_cast<std::uint16_t>(
                            (static_cast<std::uint16_t>(row[index - 2u]) << 8u) | row[index - 1u]);
                        const std::uint16_t delta = static_cast<std::uint16_t>(current - previous);
                        row[index] = static_cast<BYTE>(delta >> 8u);
                        row[index + 1u] = static_cast<BYTE>(delta);
                    }
                }
            }
            image.insert(image.end(), row.begin(), row.end());
        }
    }
    return fixed ? ZlibFixed(image) : ZlibStored(image);
}

bool WritePsd(const std::filesystem::path& path, std::uint16_t version,
    std::uint32_t width, std::uint32_t height, std::uint16_t depth, std::uint16_t colorMode,
    std::uint16_t channels, std::uint16_t compression, bool alpha) {
    const std::uint16_t alphaChannel = PsdAlphaChannel(colorMode);
    std::vector<BYTE> output = PsdPrefix(version, channels, width, height, depth, colorMode, compression);
    const std::size_t bytesPerRow = static_cast<std::size_t>(width) * (depth == 16u ? 2u : 1u);
    for (std::uint16_t channel = 0; channel < channels; ++channel) {
        for (std::uint32_t y = 0; y < height; ++y) {
            const auto row = TestRow(width, depth, channel, y,
                alpha && channel == alphaChannel);
            if (compression == 0u) {
                output.insert(output.end(), row.begin(), row.end());
            } else {
                output.push_back(static_cast<BYTE>(row.size() - 1u));
                output.insert(output.end(), row.begin(), row.end());
            }
        }
    }
    if (compression == 1u) {
        std::vector<BYTE> rebuilt = PsdPrefix(version, channels, width, height, depth, colorMode, compression);
        const std::size_t rowLength = bytesPerRow + 1u;
        for (std::uint64_t index = 0; index < static_cast<std::uint64_t>(channels) * height; ++index) {
            const std::uint32_t length = static_cast<std::uint32_t>(rowLength);
            if (version == 1u) U16(rebuilt, static_cast<std::uint16_t>(length));
            else U32(rebuilt, length);
        }
        rebuilt.insert(rebuilt.end(), output.begin() + static_cast<std::ptrdiff_t>(PsdPrefix(
            version, channels, width, height, depth, colorMode, compression).size()), output.end());
        output = std::move(rebuilt);
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(reinterpret_cast<const char*>(output.data()), static_cast<std::streamsize>(output.size()));
    return static_cast<bool>(file);
}

bool WriteBytes(const std::filesystem::path& path, const std::vector<BYTE>& bytes);

bool WritePsdZip(const std::filesystem::path& path, std::uint16_t version,
    std::uint32_t width, std::uint32_t height, std::uint16_t depth,
    std::uint16_t channels, std::uint16_t compression, bool fixed = false) {
    const bool prediction = compression == 3u;
    std::vector<BYTE> output = PsdPrefix(version, channels, width, height, depth, 3u, compression);
    const std::vector<BYTE> zip = ZipImageData(width, height, depth, channels, false,
        prediction, fixed);
    output.insert(output.end(), zip.begin(), zip.end());
    return WriteBytes(path, output);
}

bool WriteSparseDocument(const std::filesystem::path& path, std::uint16_t version,
    std::uint32_t width, std::uint32_t height) {
    constexpr std::uint16_t channels = 3u;
    const std::uint64_t rowBytes = width;
    const std::uint64_t planeBytes = rowBytes * height;
    const std::uint64_t dataStart = PsdPrefix(version, channels, width, height, 8u, 3u, 0u).size();
    const std::uint64_t fileSize = dataStart + planeBytes * channels;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    FILE_SET_SPARSE_BUFFER sparse{};
    DeviceIoControl(file, FSCTL_SET_SPARSE, &sparse, sizeof(sparse), nullptr, 0, nullptr, nullptr);
    const auto prefix = PsdPrefix(version, channels, width, height, 8u, 3u, 0u);
    DWORD written = 0;
    bool ok = WriteFile(file, prefix.data(), static_cast<DWORD>(prefix.size()), &written, nullptr) &&
        written == prefix.size();
    for (std::uint16_t channel = 0; ok && channel < channels; ++channel) {
        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(dataStart + planeBytes * channel);
        ok = SetFilePointerEx(file, position, nullptr, FILE_BEGIN) != FALSE;
        const auto row = TestRow(width, 8u, channel, 0u, false);
        ok = ok && WriteFile(file, row.data(), static_cast<DWORD>(row.size()), &written, nullptr) &&
            written == row.size();
    }
    LARGE_INTEGER end{};
    end.QuadPart = static_cast<LONGLONG>(fileSize);
    ok = ok && SetFilePointerEx(file, end, nullptr, FILE_BEGIN) != FALSE && SetEndOfFile(file) != FALSE;
    CloseHandle(file);
    return ok;
}

bool WriteSparsePsd(const std::filesystem::path& path) {
    return WriteSparseDocument(path, 1u, 40000u, 9000u);
}

bool WriteSparsePsb(const std::filesystem::path& path) {
    return WriteSparseDocument(path, 2u, 100000u, 10000u);
}

bool WriteBytes(const std::filesystem::path& path, const std::vector<BYTE>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(file);
}

bool ReadBytes(const std::filesystem::path& path, std::vector<BYTE>& bytes) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    const std::streamoff size = file.tellg();
    if (size <= 0) return false;
    bytes.resize(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(file);
}

bool WriteJpeg(const std::filesystem::path& path, BYTE red, BYTE green, BYTE blue) {
    IWICImagingFactory* factory = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IStream* stream = nullptr;
    bool ok = false;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) || !factory ||
            FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_CREATE | STGM_WRITE |
                STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream)) || !stream ||
            FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) || !encoder ||
            FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) ||
            FAILED(encoder->CreateNewFrame(&frame, nullptr)) || !frame ||
            FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(8u, 4u))) break;
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        if (FAILED(frame->SetPixelFormat(&format)) ||
            !IsEqualGUID(format, GUID_WICPixelFormat24bppBGR)) break;
        std::vector<BYTE> pixels(8u * 4u * 3u);
        for (std::size_t index = 0; index < pixels.size(); index += 3u) {
            pixels[index] = blue;
            pixels[index + 1u] = green;
            pixels[index + 2u] = red;
        }
        if (FAILED(frame->WritePixels(4u, 8u * 3u, static_cast<UINT>(pixels.size()), pixels.data())) ||
            FAILED(frame->Commit()) || FAILED(encoder->Commit())) break;
        ok = true;
    } while (false);
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();
    return ok;
}

void SetBigEndian32(std::vector<BYTE>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<BYTE>(value >> 24u);
    bytes[offset + 1u] = static_cast<BYTE>(value >> 16u);
    bytes[offset + 2u] = static_cast<BYTE>(value >> 8u);
    bytes[offset + 3u] = static_cast<BYTE>(value);
}

std::vector<BYTE> PsdResource(std::uint16_t resourceId, const std::vector<BYTE>& jpeg) {
    std::vector<BYTE> payload;
    payload.reserve(28u + jpeg.size());
    U32(payload, 1u);
    U32(payload, 8u);
    U32(payload, 4u);
    U32(payload, 24u);
    U32(payload, 8u * 4u * 3u);
    U32(payload, static_cast<std::uint32_t>(jpeg.size()));
    U16(payload, 24u);
    U16(payload, 1u);
    payload.insert(payload.end(), jpeg.begin(), jpeg.end());

    std::vector<BYTE> resource{'8', 'B', 'I', 'M'};
    U16(resource, resourceId);
    resource.push_back(0u);
    resource.push_back(0u);
    U32(resource, static_cast<std::uint32_t>(payload.size()));
    resource.insert(resource.end(), payload.begin(), payload.end());
    if ((payload.size() & 1u) != 0u) resource.push_back(0u);
    return resource;
}

bool WritePsdWithJpeg(const std::filesystem::path& path, std::uint16_t version,
    std::uint16_t resourceId, const std::vector<BYTE>& jpeg) {
    std::vector<BYTE> output = PsdPrefix(version, 3u, 8u, 4u, 8u, 3u, 0u);
    const std::vector<BYTE> resource = PsdResource(resourceId, jpeg);
    SetBigEndian32(output, 30u, static_cast<std::uint32_t>(resource.size()));
    output.insert(output.begin() + 34, resource.begin(), resource.end());
    for (std::uint16_t channel = 0; channel < 3u; ++channel) {
        for (std::size_t index = 0; index < 8u * 4u; ++index) {
            output.push_back(channel == 2u ? 255u : 0u);
        }
    }
    return WriteBytes(path, output);
}

bool WriteOverrunResourcePsd(const std::filesystem::path& path) {
    std::vector<BYTE> output = PsdPrefix(1u, 3u, 8u, 4u, 8u, 3u, 0u);
    std::vector<BYTE> resource{'8', 'B', 'I', 'M'};
    U16(resource, 1033u);
    resource.push_back(0u);
    resource.push_back(0u);
    U32(resource, 0xFFFFFFF0u);
    SetBigEndian32(output, 30u, static_cast<std::uint32_t>(resource.size()));
    output.insert(output.begin() + 34, resource.begin(), resource.end());
    return WriteBytes(path, output);
}

struct ProviderThumbnailCall {
    HRESULT result = E_FAIL;
    HBITMAP bitmap = nullptr;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    bool streamAttempted = false;
    HRESULT streamResult = E_UNEXPECTED;
    bool createAttempted = false;
    HRESULT createResult = E_UNEXPECTED;
    bool initializerQueryAttempted = false;
    HRESULT initializerQueryResult = E_UNEXPECTED;
    bool initializeAttempted = false;
    HRESULT initializeResult = E_UNEXPECTED;
    bool thumbnailAttempted = false;
    HRESULT thumbnailResult = E_UNEXPECTED;
};

bool CallProvider(const std::filesystem::path& path, ProviderThumbnailCall& call) {
    IStream* stream = nullptr;
    call.streamAttempted = true;
    call.streamResult = SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
        FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
    if (FAILED(call.streamResult) || !stream) {
        if (SUCCEEDED(call.streamResult)) call.streamResult = E_FAIL;
        return false;
    }
    IThumbnailProvider* provider = nullptr;
    IInitializeWithStream* initializer = nullptr;
    bool invoked = false;
    do {
        call.createAttempted = true;
        call.createResult = gDirectProviderHost
            ? gDirectProviderHost->CreateProvider(&provider)
            : CoCreateInstance(kProbeThumbnailClsid, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&provider));
        if (FAILED(call.createResult) || !provider) {
            if (SUCCEEDED(call.createResult)) call.createResult = E_FAIL;
            break;
        }
        call.initializerQueryAttempted = true;
        call.initializerQueryResult = provider->QueryInterface(IID_PPV_ARGS(&initializer));
        if (FAILED(call.initializerQueryResult) || !initializer) {
            if (SUCCEEDED(call.initializerQueryResult)) call.initializerQueryResult = E_NOINTERFACE;
            break;
        }
        call.initializeAttempted = true;
        call.initializeResult = initializer->Initialize(stream, 0);
        if (FAILED(call.initializeResult)) break;
        call.thumbnailAttempted = true;
        call.thumbnailResult = provider->GetThumbnail(256u, &call.bitmap, &call.alpha);
        call.result = call.thumbnailResult;
        invoked = true;
    } while (false);
    if (call.result == S_OK && !call.bitmap) call.result = E_FAIL;
    if (FAILED(call.result) && call.bitmap) {
        DeleteObject(call.bitmap);
        call.bitmap = nullptr;
    }
    if (initializer) initializer->Release();
    if (provider) provider->Release();
    stream->Release();
    return invoked;
}

bool ThumbnailForFile(const std::filesystem::path& path, bool expectSuccess) {
    ProviderThumbnailCall call;
    const bool invoked = CallProvider(path, call);
    const bool success = invoked && (expectSuccess
        ? SUCCEEDED(call.result) && call.bitmap && call.alpha == WTSAT_ARGB
        : FAILED(call.result) && !call.bitmap);
    if (call.bitmap) DeleteObject(call.bitmap);
    return success;
}

bool ThumbnailHasDominantRed(const std::filesystem::path& path) {
    ProviderThumbnailCall call;
    if (!CallProvider(path, call) || FAILED(call.result) || !call.bitmap) return false;
    DIBSECTION section{};
    const bool valid = GetObjectW(call.bitmap, sizeof(section), &section) == sizeof(section) &&
        section.dsBm.bmBits && section.dsBm.bmBitsPixel == 32;
    bool red = false;
    if (valid) {
        const auto* pixels = static_cast<const BYTE*>(section.dsBm.bmBits);
        red = pixels[2] > pixels[0] + 64u && pixels[2] > pixels[1] + 64u;
    }
    DeleteObject(call.bitmap);
    return red;
}

struct DibPixel {
    BYTE blue = 0u;
    BYTE green = 0u;
    BYTE red = 0u;
    BYTE alpha = 0u;
};

bool ReadDibPixel(const DIBSECTION& section, LONG x, LONG y, DibPixel& pixel) noexcept {
    if (!section.dsBm.bmBits || section.dsBm.bmBitsPixel != 32 ||
        section.dsBm.bmWidth <= 0 || section.dsBm.bmHeight == 0 ||
        x < 0 || y < 0 || x >= section.dsBm.bmWidth ||
        y >= std::abs(section.dsBm.bmHeight) || section.dsBm.bmWidthBytes == 0) {
        return false;
    }
    // This probe consumes CreateBgraBitmap's top-down backing. GDI's GetObject
    // may report a positive DIBSECTION height even for that top-down allocation.
    const LONG storageY = y;
    const LONG stride = std::abs(section.dsBm.bmWidthBytes);
    const auto* row = static_cast<const BYTE*>(section.dsBm.bmBits) +
        static_cast<std::size_t>(storageY) * static_cast<std::size_t>(stride);
    const BYTE* source = row + static_cast<std::size_t>(x) * 4u;
    pixel.blue = source[0];
    pixel.green = source[1];
    pixel.red = source[2];
    pixel.alpha = source[3];
    return true;
}

bool BitmapContainsExpectedPbgra(HBITMAP bitmap,
    const std::array<BYTE, 4>& expectedPixel,
    std::uint32_t sourceX, std::uint32_t sourceY,
    std::uint32_t sourceWidth, std::uint32_t sourceHeight) noexcept {
    if (!bitmap || sourceWidth == 0u || sourceHeight == 0u ||
        sourceX >= sourceWidth || sourceY >= sourceHeight) return false;
    DIBSECTION section{};
    if (GetObjectW(bitmap, sizeof(section), &section) != sizeof(section) ||
        section.dsBm.bmBitsPixel != 32 || section.dsBm.bmWidth <= 0 ||
        section.dsBm.bmHeight == 0) return false;
    const LONG width = section.dsBm.bmWidth;
    const LONG height = std::abs(section.dsBm.bmHeight);
    // The synthetic provider badge is anchored in the lower-left. The upper
    // half retains unmodified source pixels and is sufficient for this check.
    for (LONG y = 0; y < height / 2; ++y) {
        if (ProbeSourceIndex(static_cast<UINT>(y), sourceHeight,
                static_cast<UINT>(height)) != sourceY) continue;
        for (LONG x = 0; x < width; ++x) {
            if (ProbeSourceIndex(static_cast<UINT>(x), sourceWidth,
                    static_cast<UINT>(width)) != sourceX) continue;
            DibPixel actual;
            if (!ReadDibPixel(section, x, y, actual)) return false;
            if (std::abs(static_cast<int>(actual.blue) - expectedPixel[0]) <= 2 &&
                std::abs(static_cast<int>(actual.green) - expectedPixel[1]) <= 2 &&
                std::abs(static_cast<int>(actual.red) - expectedPixel[2]) <= 2 &&
                std::abs(static_cast<int>(actual.alpha) - expectedPixel[3]) <= 1) {
                return true;
            }
        }
    }
    return false;
}

bool CheckPsdPixelFixture(const std::filesystem::path& path, const wchar_t* label,
    const std::array<BYTE, 4>& expectedPixel) {
    ProviderThumbnailCall call;
    const bool invoked = CallProvider(path, call);
    DIBSECTION section{};
    const bool bitmap = call.bitmap &&
        GetObjectW(call.bitmap, sizeof(section), &section) == sizeof(section);
    const bool shape = bitmap && section.dsBm.bmBitsPixel == 32 &&
        section.dsBm.bmWidth == 8 && std::abs(section.dsBm.bmHeight) == 4;
    // (5,0) has source RGB samples above 128, so straight and once-premultiplied
    // PBGRA are observably different. Its output region is in the badge-free top half.
    const bool pixels = shape && BitmapContainsExpectedPbgra(call.bitmap, expectedPixel,
        5u, 0u, 8u, 4u);
    const bool passed = invoked && call.result == S_OK && call.alpha == WTSAT_ARGB && pixels;
    if (!passed && shape) {
        DibPixel observed{};
        if (ReadDibPixel(section, 5, 0, observed))
            std::wcout << L"sample BGRA=" << unsigned(observed.blue) << L"," << unsigned(observed.green)
                << L"," << unsigned(observed.red) << L"," << unsigned(observed.alpha)
                << L" expected=" << unsigned(expectedPixel[0]) << L"," << unsigned(expectedPixel[1])
                << L"," << unsigned(expectedPixel[2]) << L"," << unsigned(expectedPixel[3]) << L"\n";
    }
    std::wcout << label << L" PBGRA pixels: " << (passed ? L"passed" : L"failed")
        << L" (hr=0x" << std::hex << static_cast<unsigned long>(call.result)
        << std::dec << L", alpha=" << static_cast<int>(call.alpha)
        << L", shape=" << shape << L", expected=" << pixels << L")\n";
    if (call.bitmap) DeleteObject(call.bitmap);
    return passed;
}

bool WriteProviderBitmap(const std::filesystem::path& path, HBITMAP bitmap) {
    DIBSECTION section{};
    if (!bitmap || GetObjectW(bitmap, sizeof(section), &section) != sizeof(section) ||
        !section.dsBm.bmBits || section.dsBm.bmBitsPixel != 32 ||
        section.dsBm.bmWidth <= 0 || section.dsBm.bmHeight == 0) return false;
    const LONG width = section.dsBm.bmWidth;
    const LONG height = std::abs(section.dsBm.bmHeight);
    const DWORD rowBytes = static_cast<DWORD>(width) * 4u;
    const DWORD pixelBytes = rowBytes * static_cast<DWORD>(height);
    BITMAPFILEHEADER fileHeader{};
    BITMAPV5HEADER infoHeader{};
    fileHeader.bfType = 0x4D42u;
    fileHeader.bfOffBits = sizeof(fileHeader) + sizeof(infoHeader);
    fileHeader.bfSize = fileHeader.bfOffBits + pixelBytes;
    infoHeader.bV5Size = sizeof(infoHeader);
    infoHeader.bV5Width = width;
    infoHeader.bV5Height = -height;
    infoHeader.bV5Planes = 1u;
    infoHeader.bV5BitCount = 32u;
    infoHeader.bV5Compression = BI_BITFIELDS;
    infoHeader.bV5SizeImage = pixelBytes;
    infoHeader.bV5RedMask = 0x00FF0000u;
    infoHeader.bV5GreenMask = 0x0000FF00u;
    infoHeader.bV5BlueMask = 0x000000FFu;
    infoHeader.bV5AlphaMask = 0xFF000000u;
    infoHeader.bV5CSType = LCS_sRGB;
    infoHeader.bV5Intent = LCS_GM_IMAGES;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(reinterpret_cast<const char*>(&fileHeader), sizeof(fileHeader));
    file.write(reinterpret_cast<const char*>(&infoHeader), sizeof(infoHeader));
    for (LONG row = 0; row < height; ++row) {
        const auto* pixels = static_cast<const BYTE*>(section.dsBm.bmBits) +
            static_cast<std::size_t>(row) * section.dsBm.bmWidthBytes;
        file.write(reinterpret_cast<const char*>(pixels), rowBytes);
    }
    return file.good();
}

const wchar_t* ThumbnailAlphaTypeName(WTS_ALPHATYPE alpha) noexcept {
    switch (alpha) {
    case WTSAT_UNKNOWN: return L"UNKNOWN";
    case WTSAT_RGB: return L"RGB";
    case WTSAT_ARGB: return L"ARGB";
    default: return L"OTHER";
    }
}

struct ProviderBitmapStats final {
    LONG width = 0;
    LONG height = 0;
    WORD bitsPerPixel = 0;
    std::uint64_t pixelCount = 0u;
    std::uint64_t transparentPixels = 0u;
    std::uint64_t partiallyTransparentPixels = 0u;
    std::uint64_t opaquePixels = 0u;
    std::uint64_t visiblePixels = 0u;
    std::uint64_t visibleNonzeroRgbPixels = 0u;
    BYTE minimumAlpha = 255u;
    BYTE maximumAlpha = 0u;
    BYTE minimumBlue = 255u;
    BYTE maximumBlue = 0u;
    BYTE minimumGreen = 255u;
    BYTE maximumGreen = 0u;
    BYTE minimumRed = 255u;
    BYTE maximumRed = 0u;
    bool hasVisiblePixels = false;
};

bool AnalyzeProviderBitmap(HBITMAP bitmap, ProviderBitmapStats& stats) noexcept {
    DIBSECTION section{};
    if (!bitmap || GetObjectW(bitmap, sizeof(section), &section) != sizeof(section) ||
        !section.dsBm.bmBits || section.dsBm.bmWidth <= 0 || section.dsBm.bmHeight == 0 ||
        section.dsBm.bmBitsPixel != 32 || section.dsBm.bmWidthBytes <= 0) return false;

    const LONG height = std::abs(section.dsBm.bmHeight);
    const std::uint64_t minimumRowBytes = static_cast<std::uint64_t>(section.dsBm.bmWidth) * 4u;
    const LONG stride = section.dsBm.bmWidthBytes;
    if (height <= 0 || minimumRowBytes > static_cast<std::uint64_t>(stride)) return false;

    stats.width = section.dsBm.bmWidth;
    stats.height = height;
    stats.bitsPerPixel = section.dsBm.bmBitsPixel;
    stats.pixelCount = static_cast<std::uint64_t>(stats.width) *
        static_cast<std::uint64_t>(stats.height);
    const auto* pixels = static_cast<const BYTE*>(section.dsBm.bmBits);
    for (LONG y = 0; y < height; ++y) {
        const BYTE* row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        for (LONG x = 0; x < stats.width; ++x) {
            const BYTE* pixel = row + static_cast<std::size_t>(x) * 4u;
            const BYTE blue = pixel[0];
            const BYTE green = pixel[1];
            const BYTE red = pixel[2];
            const BYTE alpha = pixel[3];
            stats.minimumAlpha = (std::min)(stats.minimumAlpha, alpha);
            stats.maximumAlpha = (std::max)(stats.maximumAlpha, alpha);
            if (alpha == 0u) {
                ++stats.transparentPixels;
                continue;
            }
            ++stats.visiblePixels;
            stats.hasVisiblePixels = true;
            stats.minimumBlue = (std::min)(stats.minimumBlue, blue);
            stats.maximumBlue = (std::max)(stats.maximumBlue, blue);
            stats.minimumGreen = (std::min)(stats.minimumGreen, green);
            stats.maximumGreen = (std::max)(stats.maximumGreen, green);
            stats.minimumRed = (std::min)(stats.minimumRed, red);
            stats.maximumRed = (std::max)(stats.maximumRed, red);
            if (alpha == 255u) ++stats.opaquePixels;
            else ++stats.partiallyTransparentPixels;
            if (blue != 0u || green != 0u || red != 0u) ++stats.visibleNonzeroRgbPixels;
        }
    }
    return true;
}

void PrintStageHRESULT(const wchar_t* name, bool attempted, HRESULT result) {
    std::wcout << L" " << name << L"=";
    if (!attempted) {
        std::wcout << L"not-run";
        return;
    }
    std::wcout << L"0x" << std::hex << static_cast<unsigned long>(result) << std::dec;
}

void PrintProviderBitmapStats(HBITMAP bitmap) {
    // Pixel statistics support later reference comparison; they do not prove that
    // a format badge or other content is absent from the rendered image.
    ProviderBitmapStats stats;
    if (!AnalyzeProviderBitmap(bitmap, stats)) {
        std::wcout << L"bitmap_stats=unavailable\n";
        return;
    }
    std::wcout << L"bitmap_stats=available size=" << stats.width << L"x" << stats.height
        << L" bpp=" << stats.bitsPerPixel << L" pixels=" << stats.pixelCount
        << L" alpha_range=" << static_cast<unsigned>(stats.minimumAlpha) << L".."
        << static_cast<unsigned>(stats.maximumAlpha)
        << L" transparent=" << stats.transparentPixels
        << L" partial=" << stats.partiallyTransparentPixels
        << L" opaque=" << stats.opaquePixels
        << L" nontransparent=" << stats.visiblePixels
        << L" visible_rgb_nonzero=" << stats.visibleNonzeroRgbPixels;
    if (stats.hasVisiblePixels) {
        std::wcout << L" visible_bgr_range=B:" << static_cast<unsigned>(stats.minimumBlue)
            << L".." << static_cast<unsigned>(stats.maximumBlue)
            << L",G:" << static_cast<unsigned>(stats.minimumGreen)
            << L".." << static_cast<unsigned>(stats.maximumGreen)
            << L",R:" << static_cast<unsigned>(stats.minimumRed)
            << L".." << static_cast<unsigned>(stats.maximumRed);
    } else {
        std::wcout << L" visible_bgr_range=none";
    }
    std::wcout << L"\n";
}

bool RunIsolatedRender(const std::filesystem::path& input,
    const std::filesystem::path& output) {
    const std::filesystem::path requestedDllPath = ProviderDllPath();
    std::wcout << L"isolated-render dll_path="
        << (requestedDllPath.empty() ? L"<unresolved>" : requestedDllPath.wstring()) << L"\n";
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    PrintStageHRESULT(L"com_initialize_hr", true, apartment);
    std::wcout << L" accepted=" << (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE) << L"\n";
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) {
        std::wcout << L"isolated-render success=0\n";
        return false;
    }
    DirectProviderHost host;
    bool ok = host.Load();
    std::wcout << L"isolated-render loaded_dll="
        << (host.DllPath().empty() ? L"<unresolved>" : host.DllPath().wstring());
    PrintStageHRESULT(L"dll_load_hr", true, host.LoadResult());
    std::wcout << L"\n";
    if (ok) {
        gDirectProviderHost = &host;
        ProviderThumbnailCall call;
        const bool invoked = CallProvider(input, call);
        std::wcout << L"isolated-render provider_call invoked=" << invoked;
        PrintStageHRESULT(L"stream_hr", call.streamAttempted, call.streamResult);
        PrintStageHRESULT(L"create_provider_hr", call.createAttempted, call.createResult);
        PrintStageHRESULT(L"query_initializer_hr", call.initializerQueryAttempted,
            call.initializerQueryResult);
        PrintStageHRESULT(L"initialize_stream_hr", call.initializeAttempted, call.initializeResult);
        PrintStageHRESULT(L"get_thumbnail_hr", call.thumbnailAttempted, call.thumbnailResult);
        std::wcout << L" normalized_result=0x" << std::hex
            << static_cast<unsigned long>(call.result) << std::dec
            << L" bitmap_present=" << (call.bitmap != nullptr)
            << L" WTS_ALPHATYPE=" << static_cast<unsigned>(call.alpha)
            << L"(" << ThumbnailAlphaTypeName(call.alpha) << L")\n";
        if (call.bitmap) PrintProviderBitmapStats(call.bitmap);
        else std::wcout << L"bitmap_stats=not-available\n";
        const bool providerSucceeded = invoked && call.result == S_OK && call.bitmap;
        const bool outputWritten = providerSucceeded && WriteProviderBitmap(output, call.bitmap);
        std::wcout << L"isolated-render output_write="
            << (providerSucceeded ? (outputWritten ? L"success" : L"failed") : L"not-run")
            << L" output_format=BMP_V5\n";
        ok = providerSucceeded && outputWritten;
        if (call.bitmap) DeleteObject(call.bitmap);
        gDirectProviderHost = nullptr;
    }
    const bool unloaded = host.Unload();
    PrintStageHRESULT(L"dll_unload_hr", true, host.UnloadResult());
    std::wcout << L" success=" << (unloaded && ok) << L"\n";
    ok = unloaded && ok;
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return ok;
}

bool ShellThumbnailForFile(const std::filesystem::path& path) {
    IShellItem* item = nullptr;
    IShellItemImageFactory* factory = nullptr;
    HBITMAP bitmap = nullptr;
    const SIZE requested = {256, 256};
    bool success = false;
    do {
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) || !item) break;
        if (FAILED(item->QueryInterface(IID_PPV_ARGS(&factory))) || !factory) break;
        const HRESULT result = factory->GetImage(requested,
            SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &bitmap);
        success = SUCCEEDED(result) && bitmap != nullptr;
    } while (false);
    if (bitmap) DeleteObject(bitmap);
    if (factory) factory->Release();
    if (item) item->Release();
    return success;
}

bool RunBatch(const std::filesystem::path& source, const std::filesystem::path& root,
    std::size_t count, const wchar_t* label) {
    const std::filesystem::path folder = root / label;
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) return false;
    const auto started = std::chrono::steady_clock::now();
    for (std::size_t index = 0; index < count; ++index) {
        const std::filesystem::path target = folder / (L"item_" + std::to_wstring(index) + L".psd");
        if (!CopyFileW(source.c_str(), target.c_str(), FALSE)) return false;
        if (!ThumbnailForFile(target, true)) return false;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    std::wcout << L"batch " << label << L": " << elapsed << L" ms\n";
    return true;
}

bool RunShellBatch(const std::filesystem::path& source, std::size_t count) {
    const auto started = std::chrono::steady_clock::now();
    for (std::size_t index = 0; index < count; ++index) {
        if (!ShellThumbnailForFile(source)) return false;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    std::wcout << L"shell batch " << count << L": " << elapsed << L" ms\n";
    return true;
}

bool RunConcurrentBatch(const std::filesystem::path& source, std::size_t threadCount,
    std::size_t callsPerThread) {
    std::atomic<bool> ok{true};
    std::vector<std::thread> workers;
    workers.reserve(threadCount);
    for (std::size_t index = 0; index < threadCount; ++index) {
        workers.emplace_back([&]() {
            const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) {
                ok.store(false);
                return;
            }
            for (std::size_t call = 0; call < callsPerThread && ok.load(); ++call) {
                if (!ThumbnailForFile(source, true)) ok.store(false);
            }
            if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
        });
    }
    for (auto& worker : workers) worker.join();
    return ok.load();
}

bool RunRepeatedProviderCalls(const std::filesystem::path& source, std::size_t count,
    const wchar_t* label) {
    const auto started = std::chrono::steady_clock::now();
    for (std::size_t index = 0u; index < count; ++index) {
        if (!ThumbnailForFile(source, true)) return false;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    std::wcout << label << L": " << count << L" calls in " << elapsed << L" ms\n";
    return true;
}

bool RunMalformedStress(const std::filesystem::path& root,
    const std::filesystem::path& source, std::size_t count) {
    std::vector<BYTE> original;
    if (!ReadBytes(source, original) || original.size() < 34u) return false;
    const std::filesystem::path mutantPath = root / L"mutant.psd";
    std::uint32_t state = 0xC001D00Du;
    for (std::size_t iteration = 0u; iteration < count; ++iteration) {
        std::vector<BYTE> mutant = original;
        state = state * 1664525u + 1013904223u;
        switch (iteration % 4u) {
        case 0u:
            mutant.resize(static_cast<std::size_t>(state) % (mutant.size() + 1u));
            break;
        case 1u: {
            const std::size_t changes = 1u + (state % 8u);
            for (std::size_t change = 0u; change < changes; ++change) {
                state = state * 1664525u + 1013904223u;
                const std::size_t offset = static_cast<std::size_t>(state) % mutant.size();
                mutant[offset] ^= static_cast<BYTE>((state >> 24u) | 1u);
            }
            break;
        }
        case 2u:
            SetBigEndian32(mutant, 14u, (iteration & 1u) ? 0xFFFFFFFFu : 200000u);
            SetBigEndian32(mutant, 18u, (iteration & 1u) ? 200000u : 0xFFFFFFFFu);
            break;
        default:
            SetBigEndian32(mutant, 30u, 0xFFFFFFF0u);
            break;
        }
        if (!WriteBytes(mutantPath, mutant)) return false;
        ProviderThumbnailCall call;
        if (!CallProvider(mutantPath, call)) return false;
        const bool coherent = SUCCEEDED(call.result) ? call.bitmap != nullptr : call.bitmap == nullptr;
        if (call.bitmap) DeleteObject(call.bitmap);
        if (!coherent) return false;
    }
    std::wcout << L"Malformed/extreme stress: " << count << L" calls passed\n";
    return true;
}

std::uint64_t ProcessPrivateBytes() noexcept {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) return 0u;
    return static_cast<std::uint64_t>(counters.PrivateUsage);
}

bool RunResourceStability(const std::filesystem::path& source,
    std::size_t callsPerRound = 2000u, std::size_t warmupCalls = 512u) {
    if (callsPerRound == 0u || warmupCalls == 0u) return false;
    for (std::size_t index = 0u; index < warmupCalls; ++index) {
        if (!ThumbnailForFile(source, true)) return false;
    }
    const DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    DWORD handlesBefore = 0u;
    if (!GetProcessHandleCount(GetCurrentProcess(), &handlesBefore)) return false;
    const std::uint64_t privateBefore = ProcessPrivateBytes();
    std::array<std::uint64_t, 5u> samples{};
    for (std::size_t round = 0u; round < samples.size(); ++round) {
        if (!RunRepeatedProviderCalls(source, callsPerRound, L"Memory round")) return false;
        if (!CheckProcessHeap()) return false;
        samples[round] = ProcessPrivateBytes();
        std::wcout << L"Private bytes round " << round << L": " << samples[round] << L"\n";
    }
    const DWORD gdiAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    DWORD handlesAfter = 0u;
    if (!GetProcessHandleCount(GetCurrentProcess(), &handlesAfter)) return false;
    const std::uint64_t privateAfter = samples.back();
    constexpr std::uint64_t kAllowedPrivateGrowth = 128ull * 1024ull * 1024ull;
    const bool privateStable = privateBefore != 0u && privateAfter != 0u &&
        (privateAfter <= privateBefore || privateAfter - privateBefore <= kAllowedPrivateGrowth);
    const bool gdiStable = gdiAfter <= gdiBefore + 2u;
    const bool handlesStable = handlesAfter <= handlesBefore + 4u;
    std::wcout << L"Resource stability: private " << privateBefore << L" -> " << privateAfter
        << L", GDI " << gdiBefore << L" -> " << gdiAfter << L", handles "
        << handlesBefore << L" -> " << handlesAfter << L"\n";
    return privateStable && gdiStable && handlesStable;
}

bool CheckUnloadLifecycle(const DirectProviderHost& host, std::size_t iterations) {
    const auto getClassObject = host.GetClassObject();
    const auto canUnload = host.CanUnloadFunctionPointer();
    bool ok = getClassObject && canUnload;
    for (std::size_t iteration = 0u; ok && iteration < iterations; ++iteration) {
        IClassFactory* factory = nullptr;
        IThumbnailProvider* provider = nullptr;
        ok = SUCCEEDED(getClassObject(kProbeThumbnailClsid, IID_IClassFactory,
            reinterpret_cast<void**>(&factory))) && factory && canUnload() == S_FALSE;
        if (ok) ok = SUCCEEDED(factory->CreateInstance(nullptr, IID_IThumbnailProvider,
            reinterpret_cast<void**>(&provider))) && provider && canUnload() == S_FALSE;
        if (provider) provider->Release();
        if (ok) ok = canUnload() == S_FALSE;
        if (factory) {
            if (ok) ok = SUCCEEDED(factory->LockServer(TRUE)) && canUnload() == S_FALSE;
            if (ok) ok = SUCCEEDED(factory->LockServer(FALSE));
            factory->Release();
        }
        if (ok) ok = canUnload() == S_OK;
    }
    return ok;
}

bool CheckUnloadLifecycle() {
    DirectProviderHost host;
    if (!host.Load()) return false;
    const bool ok = CheckUnloadLifecycle(host, 1000u);
    return host.Unload() && ok;
}

bool RunInstalledSmoke() {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
        L"QiewerThumbnailInstalledSmoke";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root, error);
    std::vector<BYTE> jpeg;
    const bool fixture = WriteJpeg(root / L"embedded.jpg", 255u, 0u, 0u) &&
        ReadBytes(root / L"embedded.jpg", jpeg) &&
        WritePsdWithJpeg(root / L"qiewer_thumb_fresh_psd.psd", 1u, 1033u, jpeg) &&
        WritePsdWithJpeg(root / L"qiewer_thumb_fresh_psb.psb", 2u, 1036u, jpeg);
    const bool registered = fixture && fasticc::RegisterThumbnailProviderClass(nullptr) &&
        fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Psd, true) &&
        fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Psb, true);
    const bool psdShell = registered && ShellThumbnailForFile(root / L"qiewer_thumb_fresh_psd.psd");
    const bool psbShell = registered && ShellThumbnailForFile(root / L"qiewer_thumb_fresh_psb.psb");
    const std::wstring selectArguments = L"/select,\"" +
        (root / L"qiewer_thumb_fresh_psd.psd").wstring() + L"\"";
    const HINSTANCE explorer = ShellExecuteW(nullptr, L"open", L"explorer.exe",
        selectArguments.c_str(), nullptr, SW_SHOWNORMAL);
    const bool explorerLaunched = reinterpret_cast<INT_PTR>(explorer) > 32;
    Sleep(1000u);
    const bool psdAfterExplorer = psdShell && ShellThumbnailForFile(
        root / L"qiewer_thumb_fresh_psd.psd");
    const auto status = fasticc::QueryThumbnailProviderStatus();
    std::wcout << L"Installed Explorer-style PSD fresh file: " <<
        (psdAfterExplorer ? L"passed" : L"failed") << L"\n";
    std::wcout << L"Installed Explorer-style PSB fresh file: " <<
        (psbShell ? L"passed" : L"failed") << L"\n";
    std::wcout << L"Explorer /select launch: " <<
        (explorerLaunched ? L"passed" : L"failed") << L"\n";
    std::wcout << L"Effective registration status: " <<
        (status.classRegistered && status.psdEnabled && status.psbEnabled ? L"passed" : L"failed") <<
        L"\n";
    const bool cleanup = !registered || fasticc::UnregisterThumbnailProvider(nullptr);
    std::filesystem::remove_all(root, error);
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return psdAfterExplorer && psbShell && explorerLaunched && cleanup;
}

bool RunInstalledFileSmoke(const std::filesystem::path& path) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;
    const bool provider = ThumbnailForFile(path, true);
    const bool shell = provider && ShellThumbnailForFile(path);
    std::wcout << L"Installed Explorer-style file " << path.wstring() << L": " <<
        (provider ? L"Provider GetThumbnail passed; " : L"Provider GetThumbnail failed; ") <<
        (shell ? L"Shell passed" : L"Shell failed") << L"\n";
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return shell;
}

bool RunIconHandlerSmoke(const DirectProviderHost& host) {
    IExtractIconW* handler = nullptr;
    IPersistFile* persist = nullptr;
    bool ok = SUCCEEDED(host.CreateIconHandler(&handler)) && handler &&
        SUCCEEDED(handler->QueryInterface(IID_PPV_ARGS(&persist))) && persist &&
        SUCCEEDED(persist->Load(L"C:\\QiewerProbe\\image.jpg", STGM_READ));
    if (ok) {
        wchar_t location[MAX_PATH]{};
        int index = -1;
        UINT flags = 0u;
        ok = SUCCEEDED(handler->GetIconLocation(0u, location,
            static_cast<UINT>(std::size(location)), &index, &flags)) &&
            location[0] != L'\0' && (flags & GIL_PERCLASS) != 0u;
    }
    const auto iconPixelSize = [](HICON icon) -> SIZE {
        SIZE size{};
        if (!icon) return size;
        ICONINFO info{};
        if (!GetIconInfo(icon, &info)) return size;
        BITMAP bitmap{};
        if (info.hbmColor && GetObjectW(info.hbmColor, sizeof(bitmap), &bitmap) == static_cast<int>(sizeof(bitmap))) {
            size.cx = bitmap.bmWidth;
            size.cy = bitmap.bmHeight;
        } else if (info.hbmMask && GetObjectW(info.hbmMask, sizeof(bitmap), &bitmap) == static_cast<int>(sizeof(bitmap))) {
            size.cx = bitmap.bmWidth;
            size.cy = bitmap.bmHeight / 2;
        }
        if (info.hbmColor) DeleteObject(info.hbmColor);
        if (info.hbmMask) DeleteObject(info.hbmMask);
        return size;
    };
    // Exercise the exact Explorer boundary requested by Qiewer. The handler now
    // returns Windows' stock image-file resource and delegates extraction to the
    // Shell, so Jumbo must be a real 256px icon rather than a 32px bitmap stretched
    // by Qiewer.
    const std::array<std::pair<UINT, UINT>, 4> sizes = {{
        {16u, 16u}, {32u, 16u}, {48u, 16u}, {256u, 32u},
    }};
    for (const auto& [largeSize, smallSize] : sizes) {
        if (!ok) break;
        HICON largeIcon = nullptr;
        HICON smallIcon = nullptr;
        const HRESULT result = handler->Extract(nullptr, 0u, &largeIcon, &smallIcon,
            MAKELONG(largeSize, smallSize));
        const SIZE largePixels = iconPixelSize(largeIcon);
        const SIZE smallPixels = iconPixelSize(smallIcon);
        ok = SUCCEEDED(result) && largeIcon && smallIcon &&
            largePixels.cx == static_cast<LONG>(largeSize) &&
            largePixels.cy == static_cast<LONG>(largeSize) &&
            smallPixels.cx == static_cast<LONG>(smallSize) &&
            smallPixels.cy == static_cast<LONG>(smallSize);
        if (largeIcon) DestroyIcon(largeIcon);
        if (smallIcon) DestroyIcon(smallIcon);
    }
    if (persist) persist->Release();
    if (handler) handler->Release();
    std::wcout << L"Icon handler stock image smoke: " << (ok ? L"passed" : L"failed") << L"\n";
    return ok;
}

bool HasShellNotificationChild() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) do {
        if (entry.th32ParentProcessID == GetCurrentProcessId() &&
            _wcsicmp(entry.szExeFile, L"QiewerShellDropHost.exe") == 0) {
            found = true;
            break;
        }
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return found;
}

bool RunDropTargetSmokeForClsid(const DirectProviderHost& host, const CLSID& clsid, const wchar_t* label) {
    IDropTarget* target = nullptr;
    const HRESULT createHr = host.CreateDropTargetForClsid(clsid, &target);
    POINTL point{};
    DWORD enterEffect = DROPEFFECT_NONE;
    DWORD overEffect = DROPEFFECT_NONE;
    DWORD dropEffect = DROPEFFECT_COPY;
    const HRESULT enterHr = target
        ? target->DragEnter(nullptr, 0u, point, &enterEffect) : E_FAIL;
    const HRESULT overHr = target
        ? target->DragOver(0u, point, &overEffect) : E_FAIL;
    const HRESULT leaveHr = target ? target->DragLeave() : E_FAIL;
    // A null COM argument deliberately stops before all process launches. This
    // exercises the factory-created IDropTarget vtable and its invalid-input
    // failure path in the isolated host, with no registration or GUI launch.
    const HRESULT dropHr = target
        ? target->Drop(nullptr, 0u, point, &dropEffect) : E_FAIL;
    const bool ok = SUCCEEDED(createHr) && target && SUCCEEDED(enterHr) &&
        enterEffect == DROPEFFECT_COPY && SUCCEEDED(overHr) &&
        overEffect == DROPEFFECT_COPY && SUCCEEDED(leaveHr) &&
        dropHr == E_INVALIDARG && dropEffect == DROPEFFECT_NONE && !HasShellNotificationChild();
    std::wcout << label << L" DropTarget factory/invalid Drop: " <<
        (ok ? L"passed" : L"failed") << L" (create=0x" << std::hex <<
        static_cast<unsigned long>(createHr) << L", drop=0x" <<
        static_cast<unsigned long>(dropHr) << std::dec << L")\n";
    if (target) target->Release();
    return ok;
}

bool RunFormatConversionDropTargetSmoke(const DirectProviderHost& host) {
    return RunDropTargetSmokeForClsid(host, kProbeFormatConversionDropClsid, L"Format conversion") &&
        RunDropTargetSmokeForClsid(host, kProbeExportImageDropClsid, L"Export image");
}

bool RunIsolatedFileStress(const std::filesystem::path& path, std::size_t calls) {
    // The production COM class is registered as Apartment. Exercise the real
    // file on an STA so Windows.Data.Pdf completion behavior matches Explorer.
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;
    DirectProviderHost host;
    bool ok = host.Load();
    if (ok) {
        gDirectProviderHost = &host;
        ProviderThumbnailCall initialCall;
        const bool initialInvoked = CallProvider(path, initialCall);
        DIBSECTION initialSection{};
        const bool initialBitmap = initialCall.bitmap &&
            GetObjectW(initialCall.bitmap, sizeof(initialSection), &initialSection) == sizeof(initialSection);
        const bool initial = initialInvoked && initialCall.result == S_OK && initialBitmap;
        std::wcout << L"Initial GetThumbnail: hr=0x" << std::hex << std::uppercase <<
            static_cast<unsigned long>(initialCall.result) << std::dec << L", bitmap=" <<
            (initialBitmap ? std::to_wstring(initialSection.dsBm.bmWidth) : L"0") << L"x" <<
            (initialBitmap ? std::to_wstring(initialSection.dsBm.bmHeight) : L"0") << L"\n";
        if (initialCall.bitmap) DeleteObject(initialCall.bitmap);
        const bool repeated = initial && RunRepeatedProviderCalls(path, calls, L"Real-file single-thread");
        const bool concurrent = initial && RunConcurrentBatch(path, 8u,
            std::max<std::size_t>(1u, calls / 8u));
        const bool lifecycle = CheckUnloadLifecycle(host, 2000u);
        const std::size_t resourceCalls = std::clamp<std::size_t>(calls / 5u, 10u, 1000u);
        const std::size_t warmupCalls = std::clamp<std::size_t>(calls / 10u, 10u, 256u);
        const bool resources = initial && RunResourceStability(path, resourceCalls, warmupCalls);
        ok = initial && repeated && concurrent && lifecycle && resources;
        gDirectProviderHost = nullptr;
    }
    const bool unloaded = host.Unload();
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    std::wcout << L"Isolated real-file stress: " << ((ok && unloaded) ? L"passed" : L"failed") << L"\n";
    return ok && unloaded;
}

bool RunModelRenderedThumbnailProbe() {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;

    DirectProviderHost host;
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / L"QiewerModelThumbnailProbe";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root, error);

    // A valid OBJ/MTL fixture makes the test distinguish a real asset render from
    // the neutral fallback card. The cube fills a substantial part of the image
    // and uses a red material, while the type label remains only a small overlay.
    const std::filesystem::path objPath = root / L"rendered-model.obj";
    const std::filesystem::path mtlPath = root / L"probe.mtl";
    {
        std::ofstream mtl(mtlPath, std::ios::binary | std::ios::trunc);
        mtl << "newmtl ProbeRed\nKd 0.86 0.16 0.12\nKa 0.04 0.02 0.02\n";
    }
    {
        std::ofstream obj(objPath, std::ios::binary | std::ios::trunc);
        obj << "mtllib probe.mtl\nusemtl ProbeRed\n"
               "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
               "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
               "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\n"
               "f 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\n"
               "f 3 7 8\nf 3 8 4\nf 5 1 4\nf 5 4 8\n";
    }

    bool ok = host.Load() && std::filesystem::is_regular_file(objPath) &&
        std::filesystem::is_regular_file(mtlPath);
    IThumbnailProvider* provider = nullptr;
    IInitializeWithFile* initializer = nullptr;
    HBITMAP bitmap = nullptr;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    HRESULT createHr = E_FAIL;
    HRESULT initHr = E_FAIL;
    HRESULT thumbHr = E_FAIL;
    DIBSECTION section{};
    bool bitmapShape = false;
    bool actualModelContent = false;
    bool transparentCorner = false;
    bool opaqueModelCenter = false;
    bool opaqueBadge = false;
    if (ok) {
        createHr = host.CreateModelProvider(&provider);
        if (SUCCEEDED(createHr) && provider) {
            const HRESULT qi = provider->QueryInterface(IID_PPV_ARGS(&initializer));
            if (SUCCEEDED(qi) && initializer) {
                initHr = initializer->Initialize(objPath.c_str(), STGM_READ | STGM_SHARE_DENY_NONE);
                if (SUCCEEDED(initHr)) thumbHr = provider->GetThumbnail(192u, &bitmap, &alpha);
            }
        }
    }
    if (bitmap && GetObjectW(bitmap, sizeof(section), &section) == sizeof(section)) {
        bitmapShape = section.dsBm.bmWidth == 192 && std::abs(section.dsBm.bmHeight) == 192;
        if (section.dsBm.bmBits && section.dsBm.bmBitsPixel == 32) {
            const auto* pixels = static_cast<const std::uint8_t*>(section.dsBm.bmBits);
            const std::size_t stride = static_cast<std::size_t>(section.dsBm.bmWidthBytes);
            transparentCorner = pixels[3] == 0u;
            opaqueModelCenter = pixels[96u * stride + 96u * 4u + 3u] > 200u;
            // The shared format badge is anchored in the lower-left corner.
            opaqueBadge = pixels[174u * stride + 16u * 4u + 3u] == 255u;
            std::size_t redDominant = 0u;
            for (int y = 12; y < 170; y += 3) {
                const std::uint8_t* row = pixels + static_cast<std::size_t>(y) * stride;
                for (int x = 12; x < 170; x += 3) {
                    const std::uint8_t* px = row + static_cast<std::size_t>(x) * 4u;
                    const unsigned b = px[0], g = px[1], r = px[2];
                    if (r > g + 24u && r > b + 24u && r > 75u) ++redDominant;
                }
            }
            actualModelContent = redDominant > 180u;
        }
    }
    const bool rendered = SUCCEEDED(createHr) && SUCCEEDED(initHr) && SUCCEEDED(thumbHr) &&
        bitmap && alpha == WTSAT_ARGB && bitmapShape && actualModelContent &&
        transparentCorner && opaqueModelCenter && opaqueBadge;
    std::wcout << L"Actual OBJ model thumbnail: " << (rendered ? L"passed" : L"failed")
        << L" (create=0x" << std::hex << static_cast<unsigned long>(createHr)
        << L", init=0x" << static_cast<unsigned long>(initHr)
        << L", thumb=0x" << static_cast<unsigned long>(thumbHr) << std::dec
        << L", alpha=" << static_cast<int>(alpha)
        << L", shape=" << bitmapShape
        << L", content=" << actualModelContent
        << L", corner=" << transparentCorner
        << L", center=" << opaqueModelCenter
        << L", badge=" << opaqueBadge << L")\n";
    ok = ok && rendered;
    if (bitmap) DeleteObject(bitmap);
    if (initializer) initializer->Release();
    if (provider) provider->Release();

    ok = ok && host.CanUnload() == S_OK;
    const bool unloaded = host.Unload();
    std::filesystem::remove_all(root, error);
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return ok && unloaded;
}

bool RunModelStreamThumbnailProbe(const std::filesystem::path& fixture,
    const std::filesystem::path& output = {}) {
    // Keep this at the COM boundary that Explorer/IThumbnailCache uses: the
    // model provider receives the real FBX solely through IInitializeWithStream.
    // The probe never registers the DLL or asks the Windows shell to resolve it.
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;

    DirectProviderHost host;
    std::vector<BYTE> fixtureBytes;
    IStream* stream = nullptr;
    IThumbnailProvider* provider = nullptr;
    IInitializeWithStream* initializer = nullptr;
    HBITMAP bitmap = nullptr;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    HRESULT createHr = E_FAIL;
    HRESULT queryHr = E_FAIL;
    HRESULT initHr = E_FAIL;
    HRESULT thumbHr = E_FAIL;
    DIBSECTION section{};
    bool ok = host.Load() && std::filesystem::is_regular_file(fixture) &&
        ReadBytes(fixture, fixtureBytes) && !fixtureBytes.empty() &&
        fixtureBytes.size() <= static_cast<std::size_t>(MAXDWORD);
    if (ok) {
        // SHCreateMemStream deliberately supplies no filesystem name. This proves
        // that the provider recognizes FBX from the Shell stream itself instead
        // of accidentally depending on IInitializeWithFile or STATSTG::pwcsName.
        stream = SHCreateMemStream(fixtureBytes.data(), static_cast<UINT>(fixtureBytes.size()));
        ok = stream != nullptr;
    }
    if (ok) {
        createHr = host.CreateModelProvider(&provider);
        if (SUCCEEDED(createHr) && provider) {
            queryHr = provider->QueryInterface(IID_PPV_ARGS(&initializer));
            if (SUCCEEDED(queryHr) && initializer) {
                initHr = initializer->Initialize(stream, STGM_READ | STGM_SHARE_DENY_NONE);
                if (SUCCEEDED(initHr)) thumbHr = provider->GetThumbnail(192u, &bitmap, &alpha);
            }
        }
    }
    bool transparentCorner = false;
    bool opaqueModelCenter = false;
    bool opaqueBadge = false;
    if (bitmap && GetObjectW(bitmap, sizeof(section), &section) == sizeof(section) &&
        section.dsBm.bmBits && section.dsBm.bmBitsPixel == 32 &&
        section.dsBm.bmWidth == 192 && std::abs(section.dsBm.bmHeight) == 192) {
        const auto* pixels = static_cast<const std::uint8_t*>(section.dsBm.bmBits);
        const std::size_t stride = static_cast<std::size_t>(section.dsBm.bmWidthBytes);
        transparentCorner = pixels[3] == 0u;
        opaqueModelCenter = pixels[96u * stride + 96u * 4u + 3u] > 200u;
        opaqueBadge = pixels[174u * stride + 16u * 4u + 3u] == 255u;
    }
    const bool thumbnail = SUCCEEDED(createHr) && SUCCEEDED(queryHr) && SUCCEEDED(initHr) &&
        SUCCEEDED(thumbHr) && bitmap && alpha == WTSAT_ARGB &&
        GetObjectW(bitmap, sizeof(section), &section) == sizeof(section) &&
        section.dsBm.bmWidth == 192 && std::abs(section.dsBm.bmHeight) == 192 &&
        transparentCorner && opaqueModelCenter && opaqueBadge;
    const bool saved = output.empty() || (thumbnail && WriteProviderBitmap(output, bitmap));
    std::wcout << L"FBX IInitializeWithStream thumbnail: " <<
        (thumbnail ? L"passed" : L"failed") << L" (create=0x" << std::hex <<
        static_cast<unsigned long>(createHr) << L", query=0x" <<
        static_cast<unsigned long>(queryHr) << L", init=0x" <<
        static_cast<unsigned long>(initHr) << L", thumb=0x" <<
        static_cast<unsigned long>(thumbHr) << std::dec
        << L", alpha=" << static_cast<int>(alpha)
        << L", corner=" << transparentCorner
        << L", center=" << opaqueModelCenter
        << L", badge=" << opaqueBadge << L")\n";
    ok = ok && thumbnail && saved;
    if (bitmap) DeleteObject(bitmap);
    if (initializer) initializer->Release();
    if (provider) provider->Release();
    if (stream) stream->Release();
    ok = ok && host.CanUnload() == S_OK;
    const bool unloaded = host.Unload();
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return ok && unloaded;
}

bool RunRasterStreamThumbnailProbe(const std::filesystem::path& fixture,
    const std::filesystem::path& output = {}, UINT requestedEdge = 192u) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;
    const std::filesystem::path dll = ProviderDllPath().parent_path() / L"QiewerCmykThumbnail.dll";
    HMODULE module = LoadLibraryW(dll.c_str());
    IClassFactory* factory = nullptr;
    IThumbnailProvider* provider = nullptr;
    IInitializeWithStream* initializer = nullptr;
    IStream* stream = nullptr;
    HBITMAP bitmap = nullptr;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    HRESULT createHr = E_FAIL, initHr = E_FAIL, thumbHr = E_FAIL;
    bool ok = module && std::filesystem::is_regular_file(fixture);
    if (ok) {
        const auto getClassObject = reinterpret_cast<GetClassObjectFunction>(
            GetProcAddress(module, "DllGetClassObject"));
        createHr = getClassObject
            ? getClassObject(kProbeRasterThumbnailClsid, IID_IClassFactory,
                reinterpret_cast<void**>(&factory)) : E_NOINTERFACE;
        if (SUCCEEDED(createHr) && factory) createHr = factory->CreateInstance(
            nullptr, IID_IThumbnailProvider, reinterpret_cast<void**>(&provider));
        if (SUCCEEDED(createHr) && provider) createHr = provider->QueryInterface(
            IID_PPV_ARGS(&initializer));
        if (SUCCEEDED(createHr)) createHr = SHCreateStreamOnFileEx(fixture.c_str(),
            STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
        if (SUCCEEDED(createHr) && initializer && stream) {
            initHr = initializer->Initialize(stream, STGM_READ | STGM_SHARE_DENY_NONE);
            if (SUCCEEDED(initHr)) thumbHr = provider->GetThumbnail(requestedEdge, &bitmap, &alpha);
        }
    }
    DIBSECTION section{};
    bool opaqueBadge = false;
    if (bitmap && GetObjectW(bitmap, sizeof(section), &section) == sizeof(section) &&
        section.dsBm.bmBitsPixel == 32) {
        const int width = section.dsBm.bmWidth;
        const int height = std::abs(section.dsBm.bmHeight);
        std::wstring label = fixture.extension().wstring();
        if (!label.empty() && label.front() == L'.') label.erase(label.begin());
        std::transform(label.begin(), label.end(), label.begin(), towupper);
        const COLORREF fill = fasticc::thumbnail_badge::ColorForLabel(label);
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ oldBitmap = dc ? SelectObject(dc, bitmap) : nullptr;
        if (dc && oldBitmap) {
            for (int y = height / 2; y < height && !opaqueBadge; ++y) {
                // The shared badge contract anchors the label at lower-left.
                // Searching the opposite half rejected valid EXR/HDR output.
                for (int x = 0; x < std::max(1, width / 2); ++x) {
                    DibPixel pixel{};
                    if (GetPixel(dc, x, y) == fill && ReadDibPixel(section, x, y, pixel) &&
                        pixel.alpha == 255u) {
                        opaqueBadge = true;
                        break;
                    }
                }
            }
            SelectObject(dc, oldBitmap);
        }
        if (dc) DeleteDC(dc);
    }
    const bool expectsBadge = fasticc::thumbnail_badge_policy::HasBakedBadgeForExtension(fixture.extension().wstring());
    const bool badgeOk = expectsBadge ? opaqueBadge : !opaqueBadge;
    const bool thumbnail = SUCCEEDED(createHr) && SUCCEEDED(initHr) && SUCCEEDED(thumbHr) &&
        bitmap && badgeOk;
    const bool saved = output.empty() || (thumbnail && WriteProviderBitmap(output, bitmap));
    std::wcout << L"Raster IInitializeWithStream thumbnail: " <<
        (thumbnail ? L"passed" : L"failed") << L" (create=0x" << std::hex <<
        static_cast<unsigned long>(createHr) << L", init=0x" <<
        static_cast<unsigned long>(initHr) << L", thumb=0x" <<
        static_cast<unsigned long>(thumbHr) << std::dec << L", alpha=" << static_cast<int>(alpha)
        << L", width=" << section.dsBm.bmWidth << L", height=" << std::abs(section.dsBm.bmHeight)
        << L", badgeExpected=" << expectsBadge << L", opaqueBadge=" << opaqueBadge << L")\n";
    if (bitmap) DeleteObject(bitmap);
    if (stream) stream->Release();
    if (initializer) initializer->Release();
    if (provider) provider->Release();
    if (factory) factory->Release();
    if (module) FreeLibrary(module);
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return ok && thumbnail && saved;
}

bool RunShellStreamThumbnailProbe(const std::filesystem::path& fixture,
    const std::filesystem::path& output = {}, UINT requestedEdge = 192u) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HMODULE module = LoadLibraryW(ProviderDllPath().c_str());
    IClassFactory* factory = nullptr;
    IThumbnailProvider* provider = nullptr;
    IInitializeWithStream* initializer = nullptr;
    IStream* stream = nullptr;
    HBITMAP bitmap = nullptr;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    HRESULT hr = module ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    if (SUCCEEDED(hr)) {
        const auto getClassObject = reinterpret_cast<GetClassObjectFunction>(
            GetProcAddress(module, "DllGetClassObject"));
        hr = getClassObject ? getClassObject(kProbeThumbnailClsid, IID_IClassFactory,
            reinterpret_cast<void**>(&factory)) : E_NOINTERFACE;
    }
    if (SUCCEEDED(hr)) hr = factory->CreateInstance(nullptr, IID_IThumbnailProvider,
        reinterpret_cast<void**>(&provider));
    if (SUCCEEDED(hr)) hr = provider->QueryInterface(IID_PPV_ARGS(&initializer));
    if (SUCCEEDED(hr)) hr = SHCreateStreamOnFileEx(fixture.c_str(),
        STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
    if (SUCCEEDED(hr)) hr = initializer->Initialize(stream, STGM_READ | STGM_SHARE_DENY_NONE);
    if (SUCCEEDED(hr)) hr = provider->GetThumbnail(requestedEdge, &bitmap, &alpha);
    const bool saved = SUCCEEDED(hr) && bitmap &&
        (output.empty() || WriteProviderBitmap(output, bitmap));
    std::wcout << L"Shell IInitializeWithStream thumbnail: " <<
        (saved ? L"passed" : L"failed") << L" (hr=0x" << std::hex <<
        static_cast<unsigned long>(hr) << std::dec << L")\n";
    if (bitmap) DeleteObject(bitmap);
    if (stream) stream->Release();
    if (initializer) initializer->Release();
    if (provider) provider->Release();
    if (factory) factory->Release();
    if (module) FreeLibrary(module);
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return saved;
}

bool InspectWicCmyk(const std::filesystem::path& fixture) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromFilename(fixture.c_str(), nullptr,
        GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0u, &frame);
    WICPixelFormatGUID format{};
    UINT width = 0u, height = 0u;
    if (SUCCEEDED(hr)) hr = frame->GetPixelFormat(&format);
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr)) hr = converter->Initialize(frame, GUID_WICPixelFormat32bppCMYK,
        WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    wchar_t guid[64]{};
    StringFromGUID2(format, guid, static_cast<int>(std::size(guid)));
    std::wcout << L"WIC frame=" << guid << L" size=" << width << L"x" << height << L"\n";
    const std::array<std::pair<UINT, UINT>, 4> points = {{
        {width / 4u, height / 4u}, {width * 3u / 4u, height / 4u},
        {width / 4u, height * 3u / 4u}, {width * 3u / 4u, height * 3u / 4u}}};
    for (const auto& point : points) {
        WICRect rect{static_cast<INT>(point.first), static_cast<INT>(point.second), 1, 1};
        std::array<BYTE, 4> pixel{};
        const HRESULT copyHr = SUCCEEDED(hr)
            ? converter->CopyPixels(&rect, 4u, 4u, pixel.data()) : hr;
        std::wcout << L"CMYK " << static_cast<unsigned>(pixel[0]) << L"," <<
            static_cast<unsigned>(pixel[1]) << L"," << static_cast<unsigned>(pixel[2]) << L"," <<
            static_cast<unsigned>(pixel[3]) << L" hr=0x" << std::hex <<
            static_cast<unsigned long>(copyHr) << std::dec << L"\n";
    }
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    return SUCCEEDED(hr);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    EnableProcessHeapDiagnostics();
    if (argc == 2 && (_wcsicmp(argv[1], L"--model-thumbnails") == 0 ||
        _wcsicmp(argv[1], L"--model-static-cards") == 0)) {
        return RunModelRenderedThumbnailProbe() ? 0 : 8;
    }
    if ((argc == 3 || argc == 4) && _wcsicmp(argv[1], L"--model-stream-thumbnail") == 0) {
        return RunModelStreamThumbnailProbe(argv[2], argc == 4 ? argv[3] : L"") ? 0 : 9;
    }
    if (argc >= 3 && argc <= 5 && _wcsicmp(argv[1], L"--raster-stream-thumbnail") == 0) {
        const UINT edge = argc == 5 ? static_cast<UINT>(_wtoi(argv[4])) : 192u;
        if (edge == 0u || edge > 2048u) return 10;
        return RunRasterStreamThumbnailProbe(argv[2], argc >= 4 ? argv[3] : L"", edge) ? 0 : 10;
    }
    if (argc >= 3 && argc <= 5 && _wcsicmp(argv[1], L"--shell-stream-thumbnail") == 0) {
        const UINT edge = argc == 5 ? static_cast<UINT>(_wtoi(argv[4])) : 192u;
        if (edge == 0u || edge > 2048u) return 12;
        return RunShellStreamThumbnailProbe(argv[2], argc >= 4 ? argv[3] : L"", edge) ? 0 : 12;
    }
    if (argc == 3 && _wcsicmp(argv[1], L"--inspect-wic-cmyk") == 0) {
        return InspectWicCmyk(argv[2]) ? 0 : 11;
    }
    if (argc == 4 && _wcsicmp(argv[1], L"--isolated-render") == 0) {
        return RunIsolatedRender(argv[2], argv[3]) ? 0 : 7;
    }
    if (argc > 2 && _wcsicmp(argv[1], L"--isolated-file-stress") == 0) {
        std::size_t calls = 5000u;
        if (argc > 3) {
            wchar_t* end = nullptr;
            const unsigned long long parsed = _wcstoui64(argv[3], &end, 10);
            if (!end || *end != L'\0' || parsed == 0u || parsed > 100000u) return 6;
            calls = static_cast<std::size_t>(parsed);
        }
        return RunIsolatedFileStress(argv[2], calls) ? 0 : 6;
    }
    const bool systemIntegrationAllowed = argc > 1 &&
        _wcsicmp(argv[1], L"--allow-system-integration") == 0;
    if (systemIntegrationAllowed && argc == 3 &&
        _wcsicmp(argv[2], L"--installed-smoke") == 0) {
        return RunInstalledSmoke() ? 0 : 4;
    }
    if (systemIntegrationAllowed && argc == 4 &&
        _wcsicmp(argv[2], L"--installed-file-smoke") == 0) {
        return RunInstalledFileSmoke(argv[3]) ? 0 : 5;
    }
    const bool isolated = argc > 1 && _wcsicmp(argv[1], L"--isolated-stress") == 0;
    if (!isolated) {
        std::wcerr << L"Refusing to register the provider or call the Windows shell. "
            L"Use --isolated-stress for automatic testing. System integration "
            L"requires the explicit --allow-system-integration flag.\n";
        return 64;
    }
    const HRESULT apartment = CoInitializeEx(nullptr,
        isolated ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return 1;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / L"QiewerThumbnailProbe";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root, error);
    DirectProviderHost directHost;
    bool cleanupOk = true;
    const auto cleanup = [&]() {
        if (isolated) {
            gDirectProviderHost = nullptr;
            cleanupOk = directHost.Unload();
        } else {
            cleanupOk = fasticc::UnregisterThumbnailProvider(nullptr);
        }
        std::filesystem::remove_all(root, error);
        if (apartment == S_OK || apartment == S_FALSE) CoUninitialize();
    };
    const bool providerReady = isolated ? directHost.Load() :
        fasticc::RegisterThumbnailProviderClass(nullptr);
    if (!providerReady) {
        cleanup();
        return 2;
    }
    if (isolated) gDirectProviderHost = &directHost;
    const std::array<std::tuple<std::wstring, bool>, 17> cases = {
        std::tuple{L"small.psd", true},
        std::tuple{L"rle.psd", true},
        std::tuple{L"zip.psd", true},
        std::tuple{L"zip_prediction.psd", true},
        std::tuple{L"zip.psb", true},
        std::tuple{L"zip_prediction_16.psb", true},
        std::tuple{L"transparent.psd", true},
        std::tuple{L"gray_alpha.psd", true},
        std::tuple{L"rgb16.psd", true},
        std::tuple{L"cmyk.psd", true},
        std::tuple{L"large.psd", true},
        std::tuple{L"large.psb", true},
        std::tuple{L"truncated.psd", false},
        std::tuple{L"overrun_resource.psd", false},
        std::tuple{L"bad_zip.psd", false},
        std::tuple{L"bad_embedded.psd", false},
        std::tuple{L"non_pdf.ai", false},
    };
    bool ok = WritePsd(root / L"small.psd", 1u, 8u, 4u, 8u, 3u, 3u, 0u, false) &&
        WritePsd(root / L"rle.psd", 1u, 8u, 4u, 8u, 3u, 3u, 1u, false) &&
        WritePsdZip(root / L"zip.psd", 1u, 8u, 4u, 8u, 3u, 2u) &&
        WritePsdZip(root / L"zip_prediction.psd", 1u, 8u, 4u, 8u, 3u, 3u) &&
        WritePsdZip(root / L"zip.psb", 2u, 8u, 4u, 16u, 3u, 2u) &&
        WritePsdZip(root / L"zip_prediction_16.psb", 2u, 8u, 4u, 16u, 3u, 3u) &&
        WritePsd(root / L"transparent.psd", 1u, 8u, 4u, 8u, 3u, 4u, 0u, true) &&
        WritePsd(root / L"gray_alpha.psd", 1u, 8u, 4u, 8u, 1u, 2u, 0u, true) &&
        WritePsd(root / L"rgb16.psd", 1u, 8u, 4u, 16u, 3u, 3u, 0u, false) &&
        WritePsd(root / L"cmyk.psd", 1u, 8u, 4u, 16u, 4u, 5u, 0u, true) &&
        WriteSparsePsd(root / L"large.psd") &&
        WriteSparsePsb(root / L"large.psb") &&
        WriteBytes(root / L"truncated.psd", std::vector<BYTE>{'8', 'B', 'P', 'S', 0, 1}) &&
        WriteBytes(root / L"non_pdf.ai", std::vector<BYTE>{'A', 'I', ' ', 'd', 'a', 't', 'a'}) &&
        WriteOverrunResourcePsd(root / L"overrun_resource.psd") &&
        WriteJpeg(root / L"embedded.jpg", 255u, 0u, 0u);
    std::vector<BYTE> badZip;
    ok = ok && ReadBytes(root / L"zip.psd", badZip) && badZip.size() > 44u;
    if (ok) {
        badZip[42u] ^= 0xFFu;
        ok = WriteBytes(root / L"bad_zip.psd", badZip);
    }
    std::vector<BYTE> badJpeg{0xFFu, 0xD8u, 0x00u, 0x00u};
    ok = ok && WritePsdWithJpeg(root / L"bad_embedded.psd", 1u, 1036u, badJpeg);
    if (ok) {
        std::vector<BYTE> badEmbedded;
        ok = ReadBytes(root / L"bad_embedded.psd", badEmbedded) && badEmbedded.size() > 42u;
        if (ok) badEmbedded.resize(PsdPrefix(1u, 3u, 8u, 4u, 8u, 3u, 0u).size() +
            PsdResource(1036u, badJpeg).size());
        ok = ok && WriteBytes(root / L"bad_embedded.psd", badEmbedded);
    }
    std::vector<BYTE> embeddedJpeg;
    ok = ok && ReadBytes(root / L"embedded.jpg", embeddedJpeg) &&
        embeddedJpeg.size() >= 4u && embeddedJpeg[0] == 0xFFu && embeddedJpeg[1] == 0xD8u &&
        WritePsdWithJpeg(root / L"embedded_1033.psd", 1u, 1033u, embeddedJpeg) &&
        WritePsdWithJpeg(root / L"embedded_1036.psd", 1u, 1036u, embeddedJpeg) &&
        WritePsdWithJpeg(root / L"embedded.psb", 2u, 1033u, embeddedJpeg);
    const bool providerSelfCheck = isolated ? directHost.CanUnload() == S_OK : [&]() {
        const auto providerStatus = fasticc::QueryThumbnailProviderStatus();
        return providerStatus.providerChecked && providerStatus.providerHealthy;
    }();
    std::wcout << L"Provider self-check: " << (providerSelfCheck ? L"passed" : L"failed") << L"\n";
    ok = ok && providerSelfCheck;
    const bool iconHandler = isolated ? RunIconHandlerSmoke(directHost) : true;
    ok = ok && iconHandler;
    const bool formatConversionDropTarget = isolated
        ? RunFormatConversionDropTargetSmoke(directHost) : true;
    ok = ok && formatConversionDropTarget;
    for (const auto& [name, expected] : cases) {
        const bool result = ThumbnailForFile(root / name, expected);
        std::wcout << L"Fixture " << name << L": " << (result ? L"passed" : L"failed") << L"\n";
        ok = ok && result;
    }
    if (isolated) {
        const auto transparentExpected = ExpectedRgbPbgra(5u, 0u, 128u);
        const auto grayExpected = ExpectedGrayPbgra(5u, 0u, 128u);
        const auto cmykExpected = ExpectedCmykPbgra(5u, 0u, 128u);
        const bool transparentPixels = CheckPsdPixelFixture(root / L"transparent.psd",
            L"Transparent RGB", transparentExpected);
        const bool grayPixels = CheckPsdPixelFixture(root / L"gray_alpha.psd",
            L"Gray", grayExpected);
        const bool cmykPixels = CheckPsdPixelFixture(root / L"cmyk.psd",
            L"CMYK", cmykExpected);
        ok = ok && transparentPixels && grayPixels && cmykPixels;
    }
    const bool embedded1033 = ThumbnailForFile(root / L"embedded_1033.psd", true) &&
        ThumbnailHasDominantRed(root / L"embedded_1033.psd");
    const bool embedded1036 = ThumbnailForFile(root / L"embedded_1036.psd", true) &&
        ThumbnailHasDominantRed(root / L"embedded_1036.psd");
    const bool embeddedPsb = ThumbnailForFile(root / L"embedded.psb", true) &&
        ThumbnailHasDominantRed(root / L"embedded.psb");
    std::wcout << L"Embedded JPEG 1033: " << (embedded1033 ? L"passed" : L"failed") << L"\n";
    std::wcout << L"Embedded JPEG 1036: " << (embedded1036 ? L"passed" : L"failed") << L"\n";
    std::wcout << L"Embedded JPEG PSB: " << (embeddedPsb ? L"passed" : L"failed") << L"\n";
    ok = ok && embedded1033 && embedded1036 && embeddedPsb;
    if (!isolated) {
        ok = ok && fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Psd, true);
        const bool shellPsd = ShellThumbnailForFile(root / L"small.psd");
        std::wcout << L"Shell PSD handler path: " << (shellPsd ? L"passed" : L"failed") << L"\n";
        ok = ok && shellPsd;
        ok = ok && fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Psb, true);
        const bool shellPsb = ShellThumbnailForFile(root / L"large.psb");
        std::wcout << L"Shell PSB handler path: " << (shellPsb ? L"passed" : L"failed") << L"\n";
        ok = ok && shellPsb;
        const std::string minimalPdf =
            "%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
            "2 0 obj\n<< /Type /Pages /Kids [] /Count 0 >>\nendobj\ntrailer\n"
            "<< /Root 1 0 R >>\n%%EOF\n";
        ok = ok && WriteBytes(root / L"pdf_compatible.ai",
            std::vector<BYTE>(minimalPdf.begin(), minimalPdf.end()));
        const bool aiPdfProduced = ThumbnailForFile(root / L"pdf_compatible.ai", true);
        ok = ok && (aiPdfProduced || ThumbnailForFile(root / L"pdf_compatible.ai", false));
        std::wcout << L"AI PDF-compatible path: " << (aiPdfProduced ? L"thumbnail" : L"safe failure") << L"\n";
        ok = ok && RunBatch(root / L"small.psd", root, 100u, L"batch_100") &&
            RunBatch(root / L"small.psd", root, 500u, L"batch_500") &&
            RunBatch(root / L"small.psd", root, 1000u, L"batch_1000") &&
            RunShellBatch(root / L"small.psd", 100u) &&
            RunConcurrentBatch(root / L"small.psd", 8u, 200u);
    } else {
        const bool singleThread = RunRepeatedProviderCalls(root / L"small.psd", 10000u,
            L"Isolated single-thread");
        const bool concurrent = RunConcurrentBatch(root / L"small.psd", 8u, 2000u);
        const bool malformed = RunMalformedStress(root, root / L"zip_prediction.psd", 4096u);
        const bool resources = RunResourceStability(root / L"small.psd");
        ok = ok && singleThread && concurrent && malformed && resources;
    }
    const bool lifecycle = isolated ? CheckUnloadLifecycle(directHost, 10000u) :
        CheckUnloadLifecycle();
    std::wcout << L"DllCanUnloadNow lifecycle: " << (lifecycle ? L"passed" : L"failed") << L"\n";
    ok = ok && lifecycle;
    cleanup();
    ok = ok && cleanupOk;
    if (!ok) return 3;
    std::wcout << L"thumbnail provider probe passed\n";
    return 0;
}
