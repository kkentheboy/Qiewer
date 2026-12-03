#include "../src/shell_integration/qiewer_shell_selection.h"
#include <windows.h>
#include "../src/ipc/isolated_process_launch.h"
#include "../src/thumbnail_provider_versions.h"
#include "../src/thumbnail_badge.h"
#include "../src/thumbnail_badge_policy.h"
#include "../src/thumbnail_stream_format.h"
#include "../src/wic_color_management.h"
#include "../src/icc_color_core.h"
#include "../src/jpeg_icc_profile.h"
#include <objbase.h>
#include <ole2.h>
#include <shlobj.h>
#include <shellapi.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <shobjidl.h>
#include <shcore.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <roapi.h>
#include <psapi.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "psapi.lib")

namespace {

extern "C" IMAGE_DOS_HEADER __ImageBase;

constexpr CLSID kClsid = {
    0xACC2EEBE, 0x219F, 0x4BD4, {0x87, 0x1C, 0xB2, 0xF5, 0x7A, 0xEB, 0x2B, 0x61}};
constexpr wchar_t kClsidString[] = L"{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}";
constexpr CLSID kIconClsid = {
    0x9D35BC11, 0xE109, 0x43B2, {0xA2, 0x12, 0xDB, 0xB3, 0x38, 0x46, 0xFE, 0x16}};
constexpr wchar_t kIconClsidString[] = L"{9D35BC11-E109-43B2-A212-DBB33846FE16}";
constexpr CLSID kModelThumbnailClsid = {
    0x6A6A0C84, 0xD721, 0x4A43, {0xB3, 0xDA, 0x41, 0x2F, 0x7A, 0x54, 0x9D, 0xB2}};
constexpr wchar_t kModelThumbnailClsidString[] = L"{6A6A0C84-D721-4A43-B3DA-412F7A549DB2}";
constexpr CLSID kCompareDropClsid = {
    0x442C9D47, 0x882F, 0x4106, {0x8C, 0xC1, 0x8B, 0x0C, 0xA5, 0x8D, 0x22, 0xF8}};
constexpr wchar_t kCompareDropClsidString[] = L"{442C9D47-882F-4106-8CC1-8B0CA58D22F8}";
constexpr CLSID kFormatConversionDropClsid = {
    0x4B109C7B, 0xE95F, 0x4C82, {0x94, 0x05, 0x65, 0xEB, 0x6D, 0xBD, 0x64, 0xC1}};
constexpr wchar_t kFormatConversionDropClsidString[] = L"{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}";
constexpr CLSID kExportImageDropClsid = {
    0x7E3B5D92, 0x4C18, 0x4A65, {0xB3, 0xE1, 0x9F, 0x42, 0xD8, 0xC1, 0x05, 0xA3}};
constexpr wchar_t kExportImageDropClsidString[] = L"{7E3B5D92-4C18-4A65-B3E1-9F42D8C105A3}";
constexpr const wchar_t* kVersion = fasticc::thumbnail_versions::kShellProvider;
constexpr wchar_t kClassKey[] =
    L"Software\\Classes\\CLSID\\{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}";
constexpr wchar_t kIconClassKey[] =
    L"Software\\Classes\\CLSID\\{9D35BC11-E109-43B2-A212-DBB33846FE16}";
constexpr wchar_t kModelThumbnailClassKey[] =
    L"Software\\Classes\\CLSID\\{6A6A0C84-D721-4A43-B3DA-412F7A549DB2}";
constexpr wchar_t kCompareDropClassKey[] =
    L"Software\\Classes\\CLSID\\{442C9D47-882F-4106-8CC1-8B0CA58D22F8}";
constexpr wchar_t kFormatConversionDropClassKey[] =
    L"Software\\Classes\\CLSID\\{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}";
constexpr wchar_t kExportImageDropClassKey[] =
    L"Software\\Classes\\CLSID\\{7E3B5D92-4C18-4A65-B3E1-9F42D8C105A3}";
constexpr std::uint64_t kMaxStreamBytes = 8ull * 1024ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxResourceSection = 256ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxEmbeddedJpeg = 32ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxAiPdfBytes = 256ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxModelStreamBytes = 768ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxPsdRowBytes = 64ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxRleRows = 16ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxDecodedPixels = 4ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxZipCompressedBytes = 256ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxZipInflatedBytes = 256ull * 1024ull * 1024ull;
constexpr std::uint32_t kMaxDocumentEdge = 200000u;
constexpr UINT kMaxOutputEdge = 1024u;
constexpr DWORD kPdfLoadTimeoutMs = 3000u;
constexpr DWORD kPdfRenderTimeoutMs = 3000u;
constexpr DWORD kPreviewHostAdmissionWaitMs = 2000u;
constexpr LONG kPreviewHostSlots = 3;
constexpr ULONGLONG kThumbnailTempSafeAge100ns = 6ull * 60ull * 60ull * 10000000ull;
constexpr std::size_t kThumbnailTempCleanupLimit = 32u;

class PreviewHostAdmission final {
public:
    PreviewHostAdmission() noexcept {
        const ULONGLONG started = GetTickCount64();
        semaphore_ = CreateSemaphoreW(nullptr, kPreviewHostSlots, kPreviewHostSlots,
            L"Local\\QiewerThumbnailPreviewHostSlots.v1");
        if (semaphore_) acquired_ = WaitForSingleObject(semaphore_, kPreviewHostAdmissionWaitMs) == WAIT_OBJECT_0;
        waitMs_ = GetTickCount64() - started;
    }
    ~PreviewHostAdmission() {
        if (acquired_ && semaphore_) ReleaseSemaphore(semaphore_, 1, nullptr);
        if (semaphore_) CloseHandle(semaphore_);
    }
    PreviewHostAdmission(const PreviewHostAdmission&) = delete;
    PreviewHostAdmission& operator=(const PreviewHostAdmission&) = delete;
    bool acquired() const noexcept { return acquired_; }
    ULONGLONG waitMs() const noexcept { return waitMs_; }
private:
    HANDLE semaphore_ = nullptr;
    bool acquired_ = false;
    ULONGLONG waitMs_ = 0;
};

std::uint64_t AiPreviewProcessMemoryLimitBytes() noexcept {
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    const std::uint64_t minimum = 384ull * 1024ull * 1024ull;
    const std::uint64_t maximum = 768ull * 1024ull * 1024ull;
    if (!GlobalMemoryStatusEx(&status) || status.ullTotalPhys == 0u) return 512ull * 1024ull * 1024ull;
    return std::clamp<std::uint64_t>(status.ullTotalPhys / 16ull, minimum, maximum);
}

std::wstring HexValue(unsigned long value) {
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"0x%08lX", value);
    return buffer;
}

void AppendAiDiagnostic(const wchar_t* stage, const std::wstring& message) noexcept {
    try {
        PWSTR rawFolder = nullptr;
        std::wstring folder;
        // Independent hosts may explicitly keep diagnostics with their owned
        // artifacts. The default installed-provider destination is unchanged.
        std::array<wchar_t, 32768> diagnosticDirectory{};
        const DWORD diagnosticLength = GetEnvironmentVariableW(
            L"QIEWER_THUMBNAIL_DIAGNOSTIC_DIR", diagnosticDirectory.data(),
            static_cast<DWORD>(diagnosticDirectory.size()));
        if (diagnosticLength >= diagnosticDirectory.size()) return;
        if (diagnosticLength != 0u) {
            folder.assign(diagnosticDirectory.data(), diagnosticLength);
        } else if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr,
            &rawFolder)) && rawFolder) {
            folder = std::wstring(rawFolder) + L"\\Qiewer\\Logs";
        }
        CoTaskMemFree(rawFolder);
        if (folder.empty()) return;
        const int directoryResult = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
        if (directoryResult != ERROR_SUCCESS && directoryResult != ERROR_ALREADY_EXISTS) return;
        const std::wstring path = folder + L"\\Qiewer.log";
        SYSTEMTIME time{};
        GetLocalTime(&time);
        wchar_t prefix[160]{};
        swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u][THUMBNAIL_AI][pid=%lu][tid=%lu] ",
            time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
            time.wMilliseconds, static_cast<unsigned long>(GetCurrentProcessId()),
            static_cast<unsigned long>(GetCurrentThreadId()));
        const std::wstring line = std::wstring(prefix) + (stage ? stage : L"failure") +
            L" " + message + L"\r\n";
        const int bytesNeeded = WideCharToMultiByte(CP_UTF8, 0, line.c_str(),
            static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
        if (bytesNeeded <= 0) return;
        std::string utf8(static_cast<std::size_t>(bytesNeeded), '\0');
        if (WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()),
            utf8.data(), bytesNeeded, nullptr, nullptr) <= 0) return;
        const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        CloseHandle(file);
    } catch (...) {
        // Thumbnail diagnostics must never affect the shell provider result.
    }
}

void CleanupAgedThumbnailTempFiles() noexcept {
    static std::once_flag once;
    std::call_once(once, [] {
        std::array<wchar_t, MAX_PATH + 1> directory{};
        const DWORD length = GetTempPathW(static_cast<DWORD>(directory.size()), directory.data());
        if (length == 0 || length >= directory.size()) return;
        FILETIME nowFileTime{};
        GetSystemTimeAsFileTime(&nowFileTime);
        ULARGE_INTEGER now{};
        now.LowPart = nowFileTime.dwLowDateTime;
        now.HighPart = nowFileTime.dwHighDateTime;
        std::size_t inspected = 0u;
        std::size_t removed = 0u;
        const ULONGLONG started = GetTickCount64();
        for (const wchar_t* prefix : {L"QWP*", L"QWA*"}) {
            if (inspected >= kThumbnailTempCleanupLimit || GetTickCount64() - started > 8u) break;
            std::wstring pattern = directory.data();
            pattern += prefix;
            WIN32_FIND_DATAW data{};
            HANDLE find = FindFirstFileW(pattern.c_str(), &data);
            if (find == INVALID_HANDLE_VALUE) continue;
            do {
                if (inspected++ >= kThumbnailTempCleanupLimit || GetTickCount64() - started > 8u) break;
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
                ULARGE_INTEGER written{};
                written.LowPart = data.ftLastWriteTime.dwLowDateTime;
                written.HighPart = data.ftLastWriteTime.dwHighDateTime;
                if (now.QuadPart <= written.QuadPart || now.QuadPart - written.QuadPart < kThumbnailTempSafeAge100ns) continue;
                std::wstring path = directory.data();
                path += data.cFileName;
                if (DeleteFileW(path.c_str())) ++removed;
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
        if (inspected != 0u) AppendAiDiagnostic(L"temp-cleanup",
            L"inspected=" + std::to_wstring(inspected) + L"; removed=" + std::to_wstring(removed) +
            L"; elapsedMs=" + std::to_wstring(GetTickCount64() - started));
    });
}

std::uint64_t FileSizeOrZero(const std::wstring& path) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0u;
    ULARGE_INTEGER size{};
    size.LowPart = data.nFileSizeLow;
    size.HighPart = data.nFileSizeHigh;
    return size.QuadPart;
}

std::uint64_t ProcessPrivateBytes(HANDLE process) noexcept {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (!process || !GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
        sizeof(counters))) return 0u;
    return static_cast<std::uint64_t>(counters.PrivateUsage);
}

template <typename T>
void SafeRelease(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

template <typename TAsync>
HRESULT WaitForWinRtOperation(const TAsync& operation, DWORD timeoutMilliseconds) noexcept {
    struct CompletionSignal {
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~CompletionSignal() {
            if (event) CloseHandle(event);
        }
    };
    try {
        auto signal = std::make_shared<CompletionSignal>();
        if (!signal->event) return HRESULT_FROM_WIN32(GetLastError());
        operation.Completed([signal](const auto&, winrt::Windows::Foundation::AsyncStatus) noexcept {
            SetEvent(signal->event);
        });
        const DWORD wait = WaitForSingleObject(signal->event, timeoutMilliseconds);
        if (wait == WAIT_TIMEOUT) {
            operation.Cancel();
            operation.Completed(nullptr);
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
        if (wait != WAIT_OBJECT_0) return HRESULT_FROM_WIN32(GetLastError());
        const auto status = operation.Status();
        if (status == winrt::Windows::Foundation::AsyncStatus::Completed) return S_OK;
        if (status == winrt::Windows::Foundation::AsyncStatus::Error) return operation.ErrorCode();
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    } catch (const winrt::hresult_error& error) {
        return error.code();
    } catch (...) {
        return E_FAIL;
    }
}

std::uint16_t BigEndian16(const BYTE* data) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(data[0]) << 8u) | data[1]);
}

std::uint32_t BigEndian32(const BYTE* data) noexcept {
    return (static_cast<std::uint32_t>(data[0]) << 24u) |
        (static_cast<std::uint32_t>(data[1]) << 16u) |
        (static_cast<std::uint32_t>(data[2]) << 8u) | data[3];
}

std::uint64_t BigEndian64(const BYTE* data) noexcept {
    return (static_cast<std::uint64_t>(BigEndian32(data)) << 32u) | BigEndian32(data + 4);
}

class StreamReader {
public:
    explicit StreamReader(IStream* stream) noexcept : stream_(stream) {
        if (!stream_) return;
        STATSTG stat{};
        if (FAILED(stream_->Stat(&stat, STATFLAG_NONAME))) {
            stream_ = nullptr;
            return;
        }
        size_ = (static_cast<std::uint64_t>(stat.cbSize.HighPart) << 32u) |
            static_cast<std::uint64_t>(stat.cbSize.LowPart);
        if (size_ > kMaxStreamBytes) stream_ = nullptr;
    }

    bool valid() const noexcept { return stream_ != nullptr; }
    std::uint64_t size() const noexcept { return size_; }
    std::uint64_t position() const noexcept { return position_; }

    bool Seek(std::uint64_t position) noexcept {
        if (!stream_ || position > size_ || position > static_cast<std::uint64_t>(LLONG_MAX)) {
            return false;
        }
        LARGE_INTEGER distance{};
        distance.QuadPart = static_cast<LONGLONG>(position);
        ULARGE_INTEGER actual{};
        if (FAILED(stream_->Seek(distance, STREAM_SEEK_SET, &actual)) || actual.QuadPart != position) {
            return false;
        }
        position_ = position;
        return true;
    }

    bool Skip(std::uint64_t amount) noexcept {
        if (amount > size_ - std::min(position_, size_)) return false;
        return Seek(position_ + amount);
    }

    bool Read(void* destination, std::size_t bytes) noexcept {
        if (!stream_ || bytes > size_ - std::min(position_, size_)) return false;
        BYTE* output = static_cast<BYTE*>(destination);
        while (bytes > 0) {
            const ULONG request = static_cast<ULONG>(std::min<std::size_t>(bytes, MAXDWORD));
            ULONG received = 0;
            if (FAILED(stream_->Read(output, request, &received)) || received != request) return false;
            output += received;
            bytes -= received;
            position_ += received;
        }
        return true;
    }

    bool U16(std::uint16_t& value) noexcept {
        BYTE bytes[2]{};
        if (!Read(bytes, sizeof(bytes))) return false;
        value = BigEndian16(bytes);
        return true;
    }

    bool U32(std::uint32_t& value) noexcept {
        BYTE bytes[4]{};
        if (!Read(bytes, sizeof(bytes))) return false;
        value = BigEndian32(bytes);
        return true;
    }

    bool U64(std::uint64_t& value) noexcept {
        BYTE bytes[8]{};
        if (!Read(bytes, sizeof(bytes))) return false;
        value = BigEndian64(bytes);
        return true;
    }

private:
    IStream* stream_ = nullptr;
    std::uint64_t size_ = 0;
    std::uint64_t position_ = 0;
};

bool AddNoOverflow(std::uint64_t left, std::uint64_t right, std::uint64_t& result) noexcept {
    if (right > std::numeric_limits<std::uint64_t>::max() - left) return false;
    result = left + right;
    return true;
}

bool CheckedImageBytes(UINT width, UINT height, std::size_t& bytes) noexcept {
    bytes = 0u;
    const std::size_t widthSize = static_cast<std::size_t>(width);
    const std::size_t heightSize = static_cast<std::size_t>(height);
    if (width == 0u || height == 0u ||
        heightSize > std::numeric_limits<std::size_t>::max() / widthSize) return false;
    const std::size_t pixels = widthSize * heightSize;
    if (pixels > std::numeric_limits<std::size_t>::max() / 4u) return false;
    bytes = pixels * 4u;
    return true;
}

enum class MarkerSearchResult {
    Found,
    Missing,
    ReadFailed,
};

MarkerSearchResult FindMarker(StreamReader& reader, std::string_view marker,
    std::uint64_t maximumScan, std::uint64_t& markerOffset) {
    markerOffset = 0;
    if (!reader.Seek(0) || marker.empty()) return MarkerSearchResult::ReadFailed;
    const std::uint64_t scanLimit = std::min(reader.size(), maximumScan);
    std::vector<BYTE> buffer;
    try {
        buffer.resize(64u * 1024u + marker.size());
    } catch (...) {
        return MarkerSearchResult::ReadFailed;
    }
    std::string tail;
    std::uint64_t scanned = 0;
    while (scanned < scanLimit) {
        const std::size_t overlap = std::min<std::size_t>(tail.size(), marker.size() - 1u);
        std::copy(tail.end() - static_cast<std::ptrdiff_t>(overlap), tail.end(), buffer.begin());
        const std::size_t capacity = buffer.size() - overlap;
        const std::size_t request = static_cast<std::size_t>(std::min<std::uint64_t>(capacity, scanLimit - scanned));
        if (!reader.Read(buffer.data() + overlap, request)) return MarkerSearchResult::ReadFailed;
        const std::size_t total = overlap + request;
        const auto* begin = reinterpret_cast<const char*>(buffer.data());
        const auto found = std::search(begin, begin + total, marker.begin(), marker.end());
        if (found != begin + total) {
            markerOffset = scanned - overlap + static_cast<std::uint64_t>(found - begin);
            return MarkerSearchResult::Found;
        }
        tail.assign(begin + (total > marker.size() ? total - marker.size() : 0u), begin + total);
        scanned += request;
        if (request == 0) break;
    }
    return MarkerSearchResult::Missing;
}


struct PdfBox {
    double left = 0.0;
    double bottom = 0.0;
    double right = 0.0;
    double top = 0.0;

    bool valid() const noexcept {
        return std::isfinite(left) && std::isfinite(bottom) && std::isfinite(right) &&
            std::isfinite(top) && right > left && top > bottom;
    }
};

struct PdfPageGeometry {
    PdfBox base;
    PdfBox art;
};

bool ParsePdfNumber(std::string_view text, std::size_t& cursor, double& value) noexcept {
    while (cursor < text.size() &&
        (text[cursor] == ' ' || text[cursor] == '\t' || text[cursor] == '\r' || text[cursor] == '\n')) {
        ++cursor;
    }
    if (cursor >= text.size()) return false;
    std::size_t end = cursor;
    if (text[end] == '+' || text[end] == '-') ++end;
    bool digit = false;
    while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
        digit = true;
        ++end;
    }
    if (end < text.size() && text[end] == '.') {
        ++end;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
            digit = true;
            ++end;
        }
    }
    if (!digit) return false;
    try {
        value = std::stod(std::string(text.substr(cursor, end - cursor)));
    } catch (...) {
        return false;
    }
    cursor = end;
    return std::isfinite(value);
}

bool ParsePdfBoxArray(std::string_view text, std::size_t cursor, PdfBox& box) noexcept {
    while (cursor < text.size() &&
        (text[cursor] == ' ' || text[cursor] == '\t' || text[cursor] == '\r' || text[cursor] == '\n')) {
        ++cursor;
    }
    if (cursor >= text.size() || text[cursor] != '[') return false;
    ++cursor;
    double values[4]{};
    for (double& value : values) {
        if (!ParsePdfNumber(text, cursor, value)) return false;
    }
    PdfBox parsed{values[0], values[1], values[2], values[3]};
    if (!parsed.valid()) return false;
    box = parsed;
    return true;
}

bool ParsePdfBox(std::string_view text, std::string_view key, PdfBox& box) noexcept {
    const std::size_t keyPosition = text.find(key);
    if (keyPosition == std::string_view::npos) return false;
    std::size_t cursor = keyPosition + key.size();
    while (cursor < text.size() &&
        (text[cursor] == ' ' || text[cursor] == '\t' || text[cursor] == '\r' || text[cursor] == '\n')) {
        ++cursor;
    }
    return ParsePdfBoxArray(text, cursor, box);
}

bool ParsePdfReference(
    std::string_view text, std::string_view key, std::uint64_t& objectNumber,
    std::uint32_t& generation) noexcept {
    const std::size_t keyPosition = text.find(key);
    if (keyPosition == std::string_view::npos) return false;
    std::size_t cursor = keyPosition + key.size();
    auto parseUnsigned = [&](std::uint64_t& value) {
        while (cursor < text.size() &&
            (text[cursor] == ' ' || text[cursor] == '\t' || text[cursor] == '\r' || text[cursor] == '\n')) {
            ++cursor;
        }
        const std::size_t begin = cursor;
        value = 0u;
        while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
            if (value > (std::numeric_limits<std::uint64_t>::max() - 9u) / 10u) return false;
            value = value * 10u + static_cast<std::uint64_t>(text[cursor] - '0');
            ++cursor;
        }
        return cursor > begin;
    };
    std::uint64_t object = 0u;
    std::uint64_t gen = 0u;
    if (!parseUnsigned(object) || !parseUnsigned(gen) || gen > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    while (cursor < text.size() &&
        (text[cursor] == ' ' || text[cursor] == '\t' || text[cursor] == '\r' || text[cursor] == '\n')) {
        ++cursor;
    }
    if (cursor >= text.size() || text[cursor] != 'R') return false;
    objectNumber = object;
    generation = static_cast<std::uint32_t>(gen);
    return true;
}

std::string_view FindPdfObject(
    std::string_view payload, std::uint64_t objectNumber, std::uint32_t generation) noexcept {
    char header[64]{};
    const int written = std::snprintf(header, sizeof(header), "%llu %u obj",
        static_cast<unsigned long long>(objectNumber), static_cast<unsigned int>(generation));
    if (written <= 0 || static_cast<std::size_t>(written) >= sizeof(header)) return {};
    const std::string_view headerView(header, static_cast<std::size_t>(written));
    std::size_t position = 0u;
    while ((position = payload.find(headerView, position)) != std::string_view::npos) {
        const bool leftBoundary = position == 0u || payload[position - 1u] == '\n' ||
            payload[position - 1u] == '\r' || payload[position - 1u] == ' ' || payload[position - 1u] == '\t';
        const std::size_t afterHeader = position + headerView.size();
        const bool rightBoundary = afterHeader >= payload.size() || payload[afterHeader] == '\n' ||
            payload[afterHeader] == '\r' || payload[afterHeader] == ' ' || payload[afterHeader] == '\t' ||
            payload[afterHeader] == '<';
        if (leftBoundary && rightBoundary) {
            const std::size_t end = payload.find("endobj", afterHeader);
            if (end != std::string_view::npos && end > afterHeader) {
                return payload.substr(afterHeader, end - afterHeader);
            }
        }
        position = afterHeader;
    }
    return {};
}

bool ResolvePdfBox(
    std::string_view payload, std::string_view object, std::string_view key, PdfBox& box) noexcept {
    if (ParsePdfBox(object, key, box)) return true;
    std::uint64_t objectNumber = 0u;
    std::uint32_t generation = 0u;
    if (!ParsePdfReference(object, key, objectNumber, generation)) return false;
    const std::string_view referenced = FindPdfObject(payload, objectNumber, generation);
    if (referenced.empty()) return false;
    const std::size_t array = referenced.find('[');
    return array != std::string_view::npos && ParsePdfBoxArray(referenced, array, box);
}

bool ResolveInheritedPdfBox(
    std::string_view payload, std::string_view pageObject, std::string_view key, PdfBox& box) noexcept {
    std::string_view object = pageObject;
    for (int depth = 0; depth < 10 && !object.empty(); ++depth) {
        if (ResolvePdfBox(payload, object, key, box)) return true;
        std::uint64_t parentObject = 0u;
        std::uint32_t parentGeneration = 0u;
        if (!ParsePdfReference(object, "/Parent", parentObject, parentGeneration)) break;
        object = FindPdfObject(payload, parentObject, parentGeneration);
    }
    return false;
}

std::optional<PdfPageGeometry> ReadFirstPdfPageGeometry(
    StreamReader& reader, std::uint64_t pdfOffset) noexcept {
    // Illustrator's PDF-compatible payload often stores page boxes outside the
    // first Page dictionary (inherited through /Parent or referenced indirectly).
    // Scan enough of the PDF object table to resolve those boxes without decoding
    // the whole AI file in Explorer.
    constexpr std::uint64_t kGeometryScanBytes = 12ull * 1024ull * 1024ull;
    if (pdfOffset >= reader.size() || !reader.Seek(pdfOffset)) return std::nullopt;
    const std::size_t bytes = static_cast<std::size_t>(std::min<std::uint64_t>(
        reader.size() - pdfOffset, kGeometryScanBytes));
    if (bytes == 0u) return std::nullopt;
    std::string payload;
    try {
        payload.resize(bytes);
    } catch (...) {
        return std::nullopt;
    }
    if (!reader.Read(payload.data(), payload.size())) return std::nullopt;

    const std::string_view pdf(payload);
    std::string_view pageObject;
    std::size_t marker = 0u;
    while ((marker = pdf.find("/Type", marker)) != std::string_view::npos) {
        std::size_t cursor = marker + 5u;
        while (cursor < pdf.size() &&
            (pdf[cursor] == ' ' || pdf[cursor] == '\t' || pdf[cursor] == '\r' || pdf[cursor] == '\n')) {
            ++cursor;
        }
        if (cursor + 5u <= pdf.size() && pdf.substr(cursor, 5u) == "/Page" &&
            (cursor + 5u == pdf.size() || pdf[cursor + 5u] != 's')) {
            const std::size_t objectHeader = pdf.rfind(" obj", marker);
            if (objectHeader != std::string_view::npos) {
                const std::size_t beginLine = pdf.rfind('\n', objectHeader);
                const std::size_t begin = beginLine == std::string_view::npos ? 0u : beginLine + 1u;
                const std::size_t end = pdf.find("endobj", marker);
                if (end != std::string_view::npos && end > begin) {
                    pageObject = pdf.substr(begin, end - begin);
                    break;
                }
            }
        }
        marker = cursor + 5u;
    }
    if (pageObject.empty()) return std::nullopt;

    PdfBox media{};
    PdfBox crop{};
    PdfBox art{};
    PdfBox trim{};
    const bool hasMedia = ResolveInheritedPdfBox(pdf, pageObject, "/MediaBox", media);
    const bool hasCrop = ResolveInheritedPdfBox(pdf, pageObject, "/CropBox", crop);
    // ArtBox/TrimBox describe the intended artwork/finished page and are not
    // inherited. Resolve indirect objects, but never borrow a box from another page.
    const bool hasArt = ResolvePdfBox(pdf, pageObject, "/ArtBox", art);
    const bool hasTrim = ResolvePdfBox(pdf, pageObject, "/TrimBox", trim);
    if (!hasMedia) return std::nullopt;

    PdfPageGeometry geometry{};
    geometry.base = hasCrop ? crop : media;
    if (!geometry.base.valid()) return std::nullopt;

    // Some Illustrator files contain a tiny placeholder ArtBox even though the
    // real artboard is represented by TrimBox/CropBox. qiwer_logo2.ai is a real
    // example: ArtBox is 3x3 pt while the page is 537x379 pt. Treat a microscopic
    // ArtBox as metadata noise when a sane TrimBox is available.
    PdfBox preferred = geometry.base;
    if (hasArt && art.valid()) preferred = art;
    if (hasTrim && trim.valid()) {
        const double baseArea = (geometry.base.right - geometry.base.left) *
            (geometry.base.top - geometry.base.bottom);
        const double artArea = hasArt && art.valid()
            ? (art.right - art.left) * (art.top - art.bottom) : 0.0;
        const double trimArea = (trim.right - trim.left) * (trim.top - trim.bottom);
        const double artWidth = hasArt && art.valid() ? art.right - art.left : 0.0;
        const double artHeight = hasArt && art.valid() ? art.top - art.bottom : 0.0;
        const bool microscopicArt = hasArt && art.valid() && baseArea > 0.0 &&
            (artWidth < 8.0 || artHeight < 8.0 || artArea / baseArea < 0.001);
        if (!hasArt || microscopicArt || (baseArea > 0.0 && trimArea / baseArea > 0.999)) {
            preferred = trim;
        }
    }
    geometry.art = preferred;
    geometry.art.left = std::max(geometry.art.left, geometry.base.left);
    geometry.art.bottom = std::max(geometry.art.bottom, geometry.base.bottom);
    geometry.art.right = std::min(geometry.art.right, geometry.base.right);
    geometry.art.top = std::min(geometry.art.top, geometry.base.top);
    if (!geometry.art.valid()) geometry.art = geometry.base;

    const double baseArea = (geometry.base.right - geometry.base.left) *
        (geometry.base.top - geometry.base.bottom);
    const double artArea = (geometry.art.right - geometry.art.left) *
        (geometry.art.top - geometry.art.bottom);
    // Keep the base geometry even when no crop is required. The native Illustrator
    // fallback uses it to create a preview viewport with the real artboard ratio.
    if (!(baseArea > 0.0)) return std::nullopt;
    if (artArea / baseArea > 0.999) geometry.art = geometry.base;
    return geometry;
}

void ComputeOutputDimensions(std::uint32_t sourceWidth, std::uint32_t sourceHeight,
    UINT requestedEdge, UINT& outputWidth, UINT& outputHeight) noexcept {
    const UINT edge = std::clamp(requestedEdge, 1u, kMaxOutputEdge);
    const std::uint32_t sourceEdge = std::max(sourceWidth, sourceHeight);
    if (sourceEdge == 0) {
        outputWidth = outputHeight = 0;
        return;
    }
    const double scale = std::min(1.0, static_cast<double>(edge) / sourceEdge);
    outputWidth = std::max(1u, static_cast<UINT>(std::llround(sourceWidth * scale)));
    outputHeight = std::max(1u, static_cast<UINT>(std::llround(sourceHeight * scale)));
}

std::uint32_t SourceIndex(UINT targetIndex, std::uint32_t sourceLength, UINT targetLength) noexcept {
    const std::uint64_t numerator = (static_cast<std::uint64_t>(targetIndex) * 2u + 1u) * sourceLength;
    const std::uint32_t index = static_cast<std::uint32_t>(numerator / (static_cast<std::uint64_t>(targetLength) * 2u));
    return std::min(sourceLength - 1u, index);
}

bool CreateBgraBitmap(const std::vector<BYTE>& pixels, UINT width, UINT height, HBITMAP* result) noexcept {
    std::size_t expected = 0u;
    if (!result || !CheckedImageBytes(width, height, expected) || pixels.size() != expected) {
        return false;
    }
    *result = nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return false;
    }
    std::memcpy(bits, pixels.data(), pixels.size());
    *result = bitmap;
    return true;
}

bool BitmapHasVisibleContent(HBITMAP bitmap) noexcept {
    if (!bitmap) return false;
    BITMAP details{};
    if (GetObjectW(bitmap, sizeof(details), &details) != sizeof(details) ||
        details.bmWidth <= 0 || details.bmHeight == 0) return false;
    const UINT width = static_cast<UINT>(details.bmWidth);
    const UINT height = static_cast<UINT>(std::abs(details.bmHeight));
    if (width == 0u || height == 0u ||
        static_cast<std::uint64_t>(width) * height > kMaxDecodedPixels) return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<BYTE> pixels;
    try {
        pixels.resize(static_cast<std::size_t>(width) * height * 4u);
    } catch (...) {
        return false;
    }
    HDC dc = GetDC(nullptr);
    const bool copied = dc && GetDIBits(dc, bitmap, 0, height, pixels.data(), &info,
        DIB_RGB_COLORS) == static_cast<int>(height);
    if (dc) ReleaseDC(nullptr, dc);
    if (!copied) return false;

    std::size_t nonWhite = 0u;
    BYTE minimum = 255u;
    BYTE maximum = 0u;
    const std::size_t count = pixels.size() / 4u;
    for (std::size_t index = 0u; index < count; ++index) {
        const BYTE b = pixels[index * 4u];
        const BYTE g = pixels[index * 4u + 1u];
        const BYTE r = pixels[index * 4u + 2u];
        const BYTE luminance = static_cast<BYTE>((static_cast<UINT>(r) + g + b) / 3u);
        minimum = std::min(minimum, luminance);
        maximum = std::max(maximum, luminance);
        if (r < 248u || g < 248u || b < 248u) ++nonWhite;
    }
    // Ignore an empty white PDF compatibility page, but keep even small artwork.
    return count > 0u && nonWhite * 2000u >= count && maximum - minimum >= 6u;
}

bool BitmapHasNonZeroDimensions(HBITMAP bitmap) noexcept {
    if (!bitmap) return false;
    BITMAP details{};
    return GetObjectW(bitmap, sizeof(details), &details) == sizeof(details) &&
        details.bmWidth > 0 && details.bmHeight != 0;
}

bool CopyWicSourceToBitmap(IWICImagingFactory* factory, IWICBitmapSource* source,
    UINT requestedEdge, HBITMAP* result) {
    if (!factory || !source || !result) return false;
    *result = nullptr;
    UINT sourceWidth = 0;
    UINT sourceHeight = 0;
    if (FAILED(source->GetSize(&sourceWidth, &sourceHeight)) || sourceWidth == 0 || sourceHeight == 0) {
        return false;
    }
    if (static_cast<std::uint64_t>(sourceWidth) * sourceHeight > kMaxDecodedPixels * 64u) return false;
    UINT outputWidth = 0;
    UINT outputHeight = 0;
    ComputeOutputDimensions(sourceWidth, sourceHeight, requestedEdge, outputWidth, outputHeight);
    if (static_cast<std::uint64_t>(outputWidth) * outputHeight > kMaxDecodedPixels) return false;

    IWICBitmapSource* scaled = source;
    IWICBitmapScaler* scaler = nullptr;
    if (sourceWidth != outputWidth || sourceHeight != outputHeight) {
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source, outputWidth, outputHeight, WICBitmapInterpolationModeFant))) {
            SafeRelease(scaler);
            return false;
        }
        scaled = scaler;
    }
    IWICFormatConverter* converter = nullptr;
    const HRESULT converterHr = factory->CreateFormatConverter(&converter);
    if (FAILED(converterHr) || !converter || FAILED(converter->Initialize(
        scaled, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
        WICBitmapPaletteTypeCustom))) {
        SafeRelease(converter);
        SafeRelease(scaler);
        return false;
    }
    const std::size_t byteCount = static_cast<std::size_t>(outputWidth) * outputHeight * 4u;
    std::vector<BYTE> pixels;
    try {
        pixels.resize(byteCount);
    } catch (...) {
        SafeRelease(converter);
        SafeRelease(scaler);
        return false;
    }
    const HRESULT copyHr = converter->CopyPixels(nullptr, outputWidth * 4u,
        static_cast<UINT>(byteCount), pixels.data());
    const bool copied = SUCCEEDED(copyHr) && CreateBgraBitmap(pixels, outputWidth, outputHeight, result);
    SafeRelease(converter);
    SafeRelease(scaler);
    return copied;
}


int Base64Value(char value) noexcept {
    if (value >= 'A' && value <= 'Z') return value - 'A';
    if (value >= 'a' && value <= 'z') return value - 'a' + 26;
    if (value >= '0' && value <= '9') return value - '0' + 52;
    if (value == '+') return 62;
    if (value == '/') return 63;
    return -1;
}

bool DecodeXmlBase64(std::string_view encoded, std::vector<BYTE>& output) {
    output.clear();
    std::string compact;
    try {
        compact.reserve(encoded.size());
    } catch (...) {
        return false;
    }
    for (std::size_t index = 0; index < encoded.size();) {
        const char value = encoded[index];
        if (value == ' ' || value == '\t' || value == '\r' || value == '\n') {
            ++index;
            continue;
        }
        if (value == '&') {
            const std::size_t end = encoded.find(';', index + 1u);
            if (end == std::string_view::npos || end - index > 12u) return false;
            const std::string_view entity = encoded.substr(index, end - index + 1u);
            if (entity != "&#xA;" && entity != "&#xa;" && entity != "&#xD;" &&
                entity != "&#xd;" && entity != "&#x9;" && entity != "&#10;" &&
                entity != "&#13;" && entity != "&#9;") {
                return false;
            }
            index = end + 1u;
            continue;
        }
        if (Base64Value(value) >= 0 || value == '=') {
            compact.push_back(value);
            ++index;
            continue;
        }
        return false;
    }
    if (compact.size() < 4u || compact.size() % 4u != 0u) return false;
    try {
        output.reserve(compact.size() / 4u * 3u);
    } catch (...) {
        return false;
    }
    for (std::size_t index = 0; index < compact.size(); index += 4u) {
        const char a = compact[index];
        const char b = compact[index + 1u];
        const char c = compact[index + 2u];
        const char d = compact[index + 3u];
        const int va = Base64Value(a);
        const int vb = Base64Value(b);
        const int vc = c == '=' ? 0 : Base64Value(c);
        const int vd = d == '=' ? 0 : Base64Value(d);
        if (va < 0 || vb < 0 || vc < 0 || vd < 0) return false;
        if (c == '=' && d != '=') return false;
        if ((c == '=' || d == '=') && index + 4u != compact.size()) return false;
        const std::uint32_t block = (static_cast<std::uint32_t>(va) << 18u) |
            (static_cast<std::uint32_t>(vb) << 12u) |
            (static_cast<std::uint32_t>(vc) << 6u) |
            static_cast<std::uint32_t>(vd);
        output.push_back(static_cast<BYTE>((block >> 16u) & 0xFFu));
        if (c != '=') output.push_back(static_cast<BYTE>((block >> 8u) & 0xFFu));
        if (d != '=') output.push_back(static_cast<BYTE>(block & 0xFFu));
        if (output.size() > kMaxEmbeddedJpeg) return false;
    }
    return output.size() >= 4u && output[0] == 0xFFu && output[1] == 0xD8u;
}

bool ExtractAiXmpThumbnail(StreamReader& reader, std::vector<BYTE>& preview) {
    preview.clear();
    constexpr std::uint64_t kMaxXmpScanBytes = 16ull * 1024ull * 1024ull;
    if (!reader.Seek(0u) || reader.size() == 0u) return false;
    const std::size_t bytes = static_cast<std::size_t>(std::min<std::uint64_t>(
        reader.size(), kMaxXmpScanBytes));
    std::string payload;
    try {
        payload.resize(bytes);
    } catch (...) {
        return false;
    }
    if (!reader.Read(payload.data(), payload.size())) return false;
    const std::string_view view(payload);
    const std::size_t marker = view.find("<xmpGImg:image");
    if (marker == std::string_view::npos) return false;
    const std::size_t start = view.find('>', marker);
    if (start == std::string_view::npos) return false;
    const std::size_t end = view.find("</xmpGImg:image>", start + 1u);
    if (end == std::string_view::npos || end <= start + 1u) return false;
    const std::string_view encoded = view.substr(start + 1u, end - start - 1u);
    if (encoded.size() > kMaxEmbeddedJpeg * 2u) return false;
    return DecodeXmlBase64(encoded, preview);
}

bool DecodeJpegBytes(const std::vector<BYTE>& jpeg, UINT requestedEdge, HBITMAP* result) {
    if (!result || jpeg.size() < 4u || jpeg.size() > kMaxEmbeddedJpeg) return false;
    *result = nullptr;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, jpeg.size());
    if (!memory) return false;
    void* locked = GlobalLock(memory);
    if (!locked) {
        GlobalFree(memory);
        return false;
    }
    std::memcpy(locked, jpeg.data(), jpeg.size());
    GlobalUnlock(memory);
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream)) || !stream) {
        GlobalFree(memory);
        return false;
    }
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapSource* colorManaged = nullptr;
    bool ok = false;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) || !factory) break;
        if (FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad,
            &decoder)) || !decoder) break;
        if (FAILED(decoder->GetFrame(0, &frame)) || !frame) break;
        if (FAILED(fasticc::CreateFrameColorManagedPbgraSource(
                factory, frame, frame, &colorManaged)) || !colorManaged) break;
        ok = CopyWicSourceToBitmap(factory, colorManaged, requestedEdge, result);
    } while (false);
    SafeRelease(colorManaged);
    SafeRelease(frame);
    SafeRelease(decoder);
    SafeRelease(factory);
    SafeRelease(stream);
    return ok;
}

bool ExtractPsdPreview(StreamReader& reader, std::vector<BYTE>& preview) {
    preview.clear();
    if (!reader.Seek(0)) return false;
    BYTE header[26]{};
    if (!reader.Read(header, sizeof(header)) || std::memcmp(header, "8BPS", 4) != 0) return false;
    const std::uint16_t version = BigEndian16(header + 4);
    if (version != 1u && version != 2u) return false;
    std::uint32_t colorModeLength = 0;
    std::uint32_t resourcesLength = 0;
    if (!reader.U32(colorModeLength) || !reader.Skip(colorModeLength) ||
        !reader.U32(resourcesLength) || resourcesLength > kMaxResourceSection) return false;
    const std::uint64_t resourcesStart = reader.position();
    std::uint64_t resourcesEnd = 0;
    if (!AddNoOverflow(resourcesStart, resourcesLength, resourcesEnd) || resourcesEnd > reader.size()) return false;
    while (reader.position() + 10u <= resourcesEnd) {
        BYTE signature[4]{};
        std::uint16_t resourceId = 0;
        BYTE nameLength = 0;
        std::uint32_t dataLength = 0;
        if (!reader.Read(signature, sizeof(signature)) ||
            (std::memcmp(signature, "8BIM", 4) != 0 && std::memcmp(signature, "MeSa", 4) != 0) ||
            !reader.U16(resourceId) || !reader.Read(&nameLength, sizeof(nameLength))) return false;
        const std::uint64_t paddedName = (static_cast<std::uint64_t>(nameLength) + 1u + 1u) & ~1ull;
        if (!reader.Skip(paddedName - 1u) || !reader.U32(dataLength)) return false;
        const std::uint64_t dataStart = reader.position();
        std::uint64_t dataEnd = 0;
        if (!AddNoOverflow(dataStart, dataLength, dataEnd) || dataEnd > resourcesEnd) return false;
        if ((resourceId == 1033u || resourceId == 1036u) && dataLength >= 28u) {
            std::uint32_t format = 0;
            std::uint32_t width = 0;
            std::uint32_t height = 0;
            std::uint32_t rowBytes = 0;
            std::uint32_t totalBytes = 0;
            std::uint32_t compressedBytes = 0;
            std::uint16_t bits = 0;
            std::uint16_t planes = 0;
            if (!reader.U32(format) || !reader.U32(width) || !reader.U32(height) ||
                !reader.U32(rowBytes) || !reader.U32(totalBytes) || !reader.U32(compressedBytes) ||
                !reader.U16(bits) || !reader.U16(planes)) return false;
            const std::uint64_t available = dataLength - 28u;
            if (format == 1u && width > 0u && height > 0u && width <= kMaxDocumentEdge &&
                height <= kMaxDocumentEdge && bits == 24u && planes == 1u && compressedBytes <= available &&
                compressedBytes <= kMaxEmbeddedJpeg && compressedBytes >= 4u &&
                static_cast<std::uint64_t>(compressedBytes) <= reader.size() - reader.position()) {
                std::vector<BYTE> candidate;
                try {
                    candidate.resize(compressedBytes);
                } catch (...) {
                    return false;
                }
                if (!reader.Read(candidate.data(), candidate.size()) || candidate[0] != 0xFFu || candidate[1] != 0xD8u) {
                    return false;
                }
                if (candidate.size() > preview.size()) preview = std::move(candidate);
            }
        }
        const std::uint64_t paddedData = static_cast<std::uint64_t>(dataLength) + (dataLength & 1u);
        if (!reader.Seek(dataStart) || !reader.Skip(paddedData)) return false;
    }
    return !preview.empty();
}

bool DecodePackBits(const std::vector<BYTE>& compressed, std::size_t expected, std::vector<BYTE>& row) {
    row.clear();
    try {
        row.reserve(expected);
    } catch (...) {
        return false;
    }
    std::size_t position = 0;
    while (position < compressed.size() && row.size() < expected) {
        const std::int8_t control = static_cast<std::int8_t>(compressed[position++]);
        if (control >= 0) {
            const std::size_t count = static_cast<std::size_t>(control) + 1u;
            if (count > compressed.size() - position || count > expected - row.size()) return false;
            row.insert(row.end(), compressed.begin() + static_cast<std::ptrdiff_t>(position),
                compressed.begin() + static_cast<std::ptrdiff_t>(position + count));
            position += count;
        } else if (control != -128) {
            if (position >= compressed.size()) return false;
            const std::size_t count = static_cast<std::size_t>(1 - control);
            if (count > expected - row.size()) return false;
            row.insert(row.end(), count, compressed[position++]);
        }
    }
    return row.size() == expected;
}

class DeflateBitReader {
public:
    DeflateBitReader(const std::vector<BYTE>& data, std::size_t payloadBytes) noexcept
        : data_(data), payloadBytes_(payloadBytes) {}

    bool ReadBits(unsigned count, std::uint32_t& value) noexcept {
        value = 0u;
        if (count > 24u || bitPosition_ > payloadBytes_ * 8u ||
            count > payloadBytes_ * 8u - bitPosition_) return false;
        for (unsigned index = 0u; index < count; ++index) {
            const std::size_t byteIndex = bitPosition_ / 8u;
            const unsigned bitIndex = static_cast<unsigned>(bitPosition_ % 8u);
            value |= static_cast<std::uint32_t>((data_[byteIndex] >> bitIndex) & 1u) << index;
            ++bitPosition_;
        }
        return true;
    }

    void AlignByte() noexcept { bitPosition_ = (bitPosition_ + 7u) & ~std::size_t(7u); }
    std::size_t BytePosition() const noexcept { return bitPosition_ / 8u; }

private:
    const std::vector<BYTE>& data_;
    std::size_t payloadBytes_ = 0u;
    std::size_t bitPosition_ = 0u;
};

struct DeflateCode {
    std::uint16_t code = 0u;
    std::uint16_t symbol = 0u;
    std::uint8_t length = 0u;
};

std::uint16_t ReverseDeflateBits(std::uint16_t value, unsigned length) noexcept {
    std::uint16_t result = 0u;
    for (unsigned index = 0u; index < length; ++index) {
        result = static_cast<std::uint16_t>((result << 1u) | (value & 1u));
        value = static_cast<std::uint16_t>(value >> 1u);
    }
    return result;
}

class DeflateHuffman {
public:
    bool Build(const std::vector<std::uint8_t>& lengths) {
        codes_.clear();
        std::array<unsigned, 16u> counts{};
        unsigned maximum = 0u;
        for (std::uint8_t length : lengths) {
            if (length > 15u) return false;
            if (length != 0u) {
                ++counts[length];
                maximum = std::max(maximum, static_cast<unsigned>(length));
            }
        }
        if (maximum == 0u) return false;
        std::array<std::uint16_t, 16u> next{};
        std::uint32_t code = 0u;
        for (unsigned length = 1u; length <= 15u; ++length) {
            code = (code + counts[length - 1u]) << 1u;
            if (code + counts[length] > (1u << length)) return false;
            next[length] = static_cast<std::uint16_t>(code);
        }
        for (std::size_t symbol = 0u; symbol < lengths.size(); ++symbol) {
            const unsigned length = lengths[symbol];
            if (length == 0u) continue;
            codes_.push_back(DeflateCode{
                ReverseDeflateBits(next[length]++, length),
                static_cast<std::uint16_t>(symbol),
                static_cast<std::uint8_t>(length)});
        }
        return !codes_.empty();
    }

    bool Decode(DeflateBitReader& reader, std::uint16_t& symbol) const noexcept {
        std::uint16_t code = 0u;
        for (unsigned length = 1u; length <= 15u; ++length) {
            std::uint32_t bit = 0u;
            if (!reader.ReadBits(1u, bit)) return false;
            code = static_cast<std::uint16_t>((code << 1u) | bit);
            for (const DeflateCode& candidate : codes_) {
                if (candidate.length == length && candidate.code == code) {
                    symbol = candidate.symbol;
                    return true;
                }
            }
        }
        return false;
    }

private:
    std::vector<DeflateCode> codes_;
};

std::uint32_t Adler32(const std::vector<BYTE>& data) noexcept {
    constexpr std::uint32_t kMod = 65521u;
    std::uint32_t a = 1u;
    std::uint32_t b = 0u;
    for (BYTE value : data) {
        a = (a + value) % kMod;
        b = (b + a) % kMod;
    }
    return (b << 16u) | a;
}

bool InflateZlib(const std::vector<BYTE>& compressed, std::size_t expected,
    std::vector<BYTE>& output) {
    output.clear();
    if (compressed.size() < 6u || expected > kMaxZipInflatedBytes || expected > SIZE_MAX) return false;
    const BYTE cmf = compressed[0];
    const BYTE flg = compressed[1];
    if ((cmf & 0x0Fu) != 8u || (cmf & 0xF0u) > 0x70u ||
        ((static_cast<unsigned>(cmf) << 8u) | flg) % 31u != 0u || (flg & 0x20u) != 0u) {
        return false;
    }
    // The zlib header is byte-aligned; keep the deflate payload alive for the
    // bit reader and verify the Adler-32 trailer against the original buffer.
    const std::vector<BYTE> deflateData(compressed.begin() + 2, compressed.end() - 4);
    DeflateBitReader deflateReader(deflateData, deflateData.size());
    try {
        output.reserve(expected);
    } catch (...) {
        return false;
    }
    const std::array<std::uint32_t, 29u> lengthBase = {
        3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 13u, 15u, 17u, 19u, 23u, 27u,
        31u, 35u, 43u, 51u, 59u, 67u, 83u, 99u, 115u, 131u, 163u, 195u, 227u, 258u};
    const std::array<std::uint8_t, 29u> lengthExtra = {
        0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 1u, 1u, 1u, 2u, 2u, 2u, 2u,
        3u, 3u, 3u, 3u, 4u, 4u, 4u, 4u, 5u, 5u, 5u, 5u, 0u};
    const std::array<std::uint32_t, 30u> distanceBase = {
        1u, 2u, 3u, 4u, 5u, 7u, 9u, 13u, 17u, 25u, 33u, 49u, 65u, 97u, 129u,
        193u, 257u, 385u, 513u, 769u, 1025u, 1537u, 2049u, 3073u, 4097u,
        6145u, 8193u, 12289u, 16385u, 24577u};
    const std::array<std::uint8_t, 30u> distanceExtra = {
        0u, 0u, 0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u, 4u, 4u, 5u, 5u, 6u,
        6u, 7u, 7u, 8u, 8u, 9u, 9u, 10u, 10u, 11u, 11u, 12u, 12u, 13u, 13u};
    bool finalBlock = false;
    while (!finalBlock) {
        std::uint32_t final = 0u;
        std::uint32_t blockType = 0u;
        if (!deflateReader.ReadBits(1u, final) || !deflateReader.ReadBits(2u, blockType) ||
            blockType == 3u) return false;
        finalBlock = final != 0u;
        if (blockType == 0u) {
            deflateReader.AlignByte();
            std::uint32_t length = 0u;
            std::uint32_t inverse = 0u;
            if (!deflateReader.ReadBits(16u, length) || !deflateReader.ReadBits(16u, inverse) ||
                (length ^ inverse) != 0xFFFFu || length > expected - output.size()) return false;
            for (std::uint32_t index = 0u; index < length; ++index) {
                std::uint32_t value = 0u;
                if (!deflateReader.ReadBits(8u, value)) return false;
                output.push_back(static_cast<BYTE>(value));
            }
            continue;
        }

        DeflateHuffman literalTree;
        DeflateHuffman distanceTree;
        if (blockType == 1u) {
            std::vector<std::uint8_t> literalLengths(288u, 0u);
            for (std::size_t index = 0u; index <= 143u; ++index) literalLengths[index] = 8u;
            for (std::size_t index = 144u; index <= 255u; ++index) literalLengths[index] = 9u;
            for (std::size_t index = 256u; index <= 279u; ++index) literalLengths[index] = 7u;
            for (std::size_t index = 280u; index < literalLengths.size(); ++index) literalLengths[index] = 8u;
            if (!literalTree.Build(literalLengths) ||
                !distanceTree.Build(std::vector<std::uint8_t>(32u, 5u))) return false;
        } else {
            std::uint32_t value = 0u;
            if (!deflateReader.ReadBits(5u, value)) return false;
            const std::size_t literalCount = static_cast<std::size_t>(value) + 257u;
            if (!deflateReader.ReadBits(5u, value)) return false;
            const std::size_t distanceCount = static_cast<std::size_t>(value) + 1u;
            if (!deflateReader.ReadBits(4u, value)) return false;
            const std::size_t codeLengthCount = static_cast<std::size_t>(value) + 4u;
            if (literalCount > 286u || distanceCount > 32u) return false;
            constexpr std::array<unsigned, 19u> codeLengthOrder = {
                16u, 17u, 18u, 0u, 8u, 7u, 9u, 6u, 10u, 5u, 11u, 4u, 12u,
                3u, 13u, 2u, 14u, 1u, 15u};
            std::vector<std::uint8_t> codeLengthLengths(19u, 0u);
            for (std::size_t index = 0u; index < codeLengthCount; ++index) {
                if (!deflateReader.ReadBits(3u, value)) return false;
                codeLengthLengths[codeLengthOrder[index]] = static_cast<std::uint8_t>(value);
            }
            DeflateHuffman codeLengthTree;
            if (!codeLengthTree.Build(codeLengthLengths)) return false;
            std::vector<std::uint8_t> lengths(literalCount + distanceCount, 0u);
            for (std::size_t index = 0u; index < lengths.size();) {
                std::uint16_t symbol = 0u;
                if (!codeLengthTree.Decode(deflateReader, symbol)) return false;
                if (symbol <= 15u) {
                    lengths[index++] = static_cast<std::uint8_t>(symbol);
                } else if (symbol == 16u) {
                    if (index == 0u || !deflateReader.ReadBits(2u, value)) return false;
                    const std::size_t repeat = static_cast<std::size_t>(value) + 3u;
                    if (repeat > lengths.size() - index) return false;
                    std::fill_n(lengths.begin() + static_cast<std::ptrdiff_t>(index), repeat,
                        lengths[index - 1u]);
                    index += repeat;
                } else if (symbol == 17u || symbol == 18u) {
                    const unsigned extra = symbol == 17u ? 3u : 7u;
                    const std::size_t base = symbol == 17u ? 3u : 11u;
                    if (!deflateReader.ReadBits(extra, value)) return false;
                    const std::size_t repeat = static_cast<std::size_t>(value) + base;
                    if (repeat > lengths.size() - index) return false;
                    std::fill_n(lengths.begin() + static_cast<std::ptrdiff_t>(index), repeat,
                        static_cast<std::uint8_t>(0u));
                    index += repeat;
                } else {
                    return false;
                }
            }
            if (!literalTree.Build(std::vector<std::uint8_t>(lengths.begin(),
                lengths.begin() + static_cast<std::ptrdiff_t>(literalCount)))) return false;
            std::vector<std::uint8_t> distanceLengths(
                lengths.begin() + static_cast<std::ptrdiff_t>(literalCount), lengths.end());
            if (std::all_of(distanceLengths.begin(), distanceLengths.end(),
                [](std::uint8_t length) { return length == 0u; })) {
                distanceLengths[0] = 1u;
            }
            if (!distanceTree.Build(distanceLengths)) return false;
        }
        for (;;) {
            std::uint16_t symbol = 0u;
            if (!literalTree.Decode(deflateReader, symbol)) return false;
            if (symbol < 256u) {
                if (output.size() >= expected) return false;
                output.push_back(static_cast<BYTE>(symbol));
            } else if (symbol == 256u) {
                break;
            } else {
                const std::size_t lengthIndex = static_cast<std::size_t>(symbol) - 257u;
                if (lengthIndex >= lengthBase.size()) return false;
                std::uint32_t extraValue = 0u;
                if (!deflateReader.ReadBits(lengthExtra[lengthIndex], extraValue)) return false;
                const std::size_t length = static_cast<std::size_t>(lengthBase[lengthIndex]) + extraValue;
                if (length > expected - output.size()) return false;
                std::uint16_t distanceSymbol = 0u;
                if (!distanceTree.Decode(deflateReader, distanceSymbol) ||
                    distanceSymbol >= distanceBase.size()) return false;
                if (!deflateReader.ReadBits(distanceExtra[distanceSymbol], extraValue)) return false;
                const std::size_t distance = static_cast<std::size_t>(distanceBase[distanceSymbol]) + extraValue;
                if (distance == 0u || distance > output.size()) return false;
                for (std::size_t index = 0u; index < length; ++index) {
                    output.push_back(output[output.size() - distance]);
                }
            }
        }
    }
    deflateReader.AlignByte();
    if (!finalBlock || deflateReader.BytePosition() != deflateData.size() ||
        output.size() != expected) return false;
    const std::uint32_t expectedAdler =
        (static_cast<std::uint32_t>(compressed[compressed.size() - 4u]) << 24u) |
        (static_cast<std::uint32_t>(compressed[compressed.size() - 3u]) << 16u) |
        (static_cast<std::uint32_t>(compressed[compressed.size() - 2u]) << 8u) |
        compressed[compressed.size() - 1u];
    return Adler32(output) == expectedAdler;
}

bool ApplyZipPrediction(std::vector<BYTE>& pixels, std::size_t rowBytes,
    std::uint32_t height, std::uint16_t channels, std::uint16_t depth) {
    if (rowBytes == 0u || height == 0u ||
        static_cast<std::size_t>(height) > std::numeric_limits<std::size_t>::max() / rowBytes) {
        return false;
    }
    const std::size_t channelBytes = rowBytes * static_cast<std::size_t>(height);
    if (channels == 0u || static_cast<std::size_t>(channels) >
        std::numeric_limits<std::size_t>::max() / channelBytes ||
        pixels.size() != channelBytes * channels) return false;
    for (std::uint16_t channel = 0u; channel < channels; ++channel) {
        BYTE* plane = pixels.data() + static_cast<std::size_t>(channel) * channelBytes;
        for (std::uint32_t y = 0u; y < height; ++y) {
            BYTE* row = plane + static_cast<std::size_t>(y) * rowBytes;
            if (depth == 8u) {
                for (std::size_t x = 1u; x < rowBytes; ++x) {
                    row[x] = static_cast<BYTE>(row[x] + row[x - 1u]);
                }
            } else {
                for (std::size_t x = 2u; x < rowBytes; x += 2u) {
                    const std::uint16_t previous = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(row[x - 2u]) << 8u) | row[x - 1u]);
                    const std::uint16_t delta = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(row[x]) << 8u) | row[x + 1u]);
                    const std::uint16_t value = static_cast<std::uint16_t>(previous + delta);
                    row[x] = static_cast<BYTE>(value >> 8u);
                    row[x + 1u] = static_cast<BYTE>(value);
                }
            }
        }
    }
    return true;
}

bool ReadPsdDocumentIccResource(StreamReader& reader, std::uint32_t resourcesLength,
    std::vector<BYTE>& profile) {
    profile.clear();
    const std::uint64_t resourcesStart = reader.position();
    std::uint64_t resourcesEnd = 0u;
    if (!AddNoOverflow(resourcesStart, resourcesLength, resourcesEnd) || resourcesEnd > reader.size()) {
        return false;
    }
    const auto finishFailSoft = [&]() noexcept {
        return reader.Seek(resourcesEnd);
    };
    while (reader.position() + 10u <= resourcesEnd) {
        BYTE signature[4]{};
        std::uint16_t resourceId = 0u;
        BYTE nameLength = 0u;
        std::uint32_t dataLength = 0u;
        if (!reader.Read(signature, sizeof(signature)) ||
            (std::memcmp(signature, "8BIM", 4u) != 0 && std::memcmp(signature, "MeSa", 4u) != 0) ||
            !reader.U16(resourceId) || !reader.Read(&nameLength, sizeof(nameLength))) {
            return finishFailSoft();
        }
        const std::uint64_t paddedName =
            (static_cast<std::uint64_t>(nameLength) + 2u) & ~1ull;
        if (!reader.Skip(paddedName - 1u) || !reader.U32(dataLength)) {
            return finishFailSoft();
        }
        const std::uint64_t dataStart = reader.position();
        std::uint64_t dataEnd = 0u;
        if (!AddNoOverflow(dataStart, dataLength, dataEnd) || dataEnd > resourcesEnd) {
            return finishFailSoft();
        }
        if (resourceId == 1039u && dataLength >= 128u &&
            dataLength <= fasticc::icc_core::kMaximumProfileBytes) {
            std::vector<BYTE> candidate;
            try {
                candidate.resize(dataLength);
            } catch (...) {
                return finishFailSoft();
            }
            if (!reader.Read(candidate.data(), candidate.size())) return finishFailSoft();
            if (fasticc::icc_core::ValidateProfileBytes(candidate)) {
                profile = std::move(candidate);
                return reader.Seek(resourcesEnd);
            }
        }
        const std::uint64_t paddedData = static_cast<std::uint64_t>(dataLength) + (dataLength & 1u);
        if (!reader.Seek(dataStart) || !reader.Skip(paddedData)) return finishFailSoft();
    }
    return reader.Seek(resourcesEnd);
}

bool TransformPixelsWithDocumentIcc(REFWICPixelFormatGUID sourceFormat,
    UINT width, UINT height, const std::vector<BYTE>& sourcePixels,
    const std::vector<BYTE>& iccProfile, std::vector<BYTE>& output) {
    output.clear();
    if (width == 0u || height == 0u || sourcePixels.empty() || iccProfile.empty()) return false;
    const std::uint64_t stride64 = static_cast<std::uint64_t>(width) * 4u;
    const std::uint64_t bytes64 = stride64 * height;
    if (stride64 > UINT_MAX || bytes64 > UINT_MAX || bytes64 != sourcePixels.size()) return false;

    IWICImagingFactory* factory = nullptr;
    IWICBitmap* sourceBitmap = nullptr;
    IWICBitmapSource* transformed = nullptr;
    bool ok = false;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) || !factory) break;
        if (FAILED(factory->CreateBitmapFromMemory(width, height, sourceFormat,
                static_cast<UINT>(stride64), static_cast<UINT>(bytes64),
                const_cast<BYTE*>(sourcePixels.data()), &sourceBitmap)) || !sourceBitmap) break;
        if (FAILED(fasticc::CreateIccColorManagedPbgraSource(
                factory, sourceBitmap, iccProfile, &transformed)) || !transformed) break;
        try {
            output.resize(static_cast<std::size_t>(bytes64));
        } catch (...) {
            break;
        }
        if (FAILED(transformed->CopyPixels(nullptr, static_cast<UINT>(stride64),
                static_cast<UINT>(bytes64), output.data()))) {
            output.clear();
            break;
        }
        ok = true;
    } while (false);
    SafeRelease(transformed);
    SafeRelease(sourceBitmap);
    SafeRelease(factory);
    return ok;
}

bool DecodePsdComposite(StreamReader& reader, UINT requestedEdge, std::vector<BYTE>& pixels,
    UINT& outputWidth, UINT& outputHeight) {
    pixels.clear();
    outputWidth = outputHeight = 0;
    if (!reader.Seek(0)) return false;
    BYTE header[26]{};
    if (!reader.Read(header, sizeof(header)) || std::memcmp(header, "8BPS", 4) != 0) return false;
    const std::uint16_t version = BigEndian16(header + 4);
    const std::uint16_t channels = BigEndian16(header + 12);
    const std::uint32_t height = BigEndian32(header + 14);
    const std::uint32_t width = BigEndian32(header + 18);
    const std::uint16_t depth = BigEndian16(header + 22);
    const std::uint16_t colorMode = BigEndian16(header + 24);
    const std::uint16_t minimumChannels = colorMode == 4u ? 4u : (colorMode == 3u ? 3u : 1u);
    if ((version != 1u && version != 2u) || channels < minimumChannels || channels > 32u ||
        width == 0u || height == 0u || width > kMaxDocumentEdge || height > kMaxDocumentEdge ||
        (depth != 8u && depth != 16u) || (colorMode != 1u && colorMode != 3u && colorMode != 4u)) {
        return false;
    }
    const std::uint64_t rowBytes64 = static_cast<std::uint64_t>(width) * (depth == 16u ? 2u : 1u);
    if (rowBytes64 == 0u || rowBytes64 > kMaxPsdRowBytes || rowBytes64 > SIZE_MAX) return false;
    const std::size_t rowBytes = static_cast<std::size_t>(rowBytes64);
    ComputeOutputDimensions(width, height, requestedEdge, outputWidth, outputHeight);
    const std::uint64_t outputPixels64 = static_cast<std::uint64_t>(outputWidth) * outputHeight;
    if (outputPixels64 == 0u || outputPixels64 > kMaxDecodedPixels) return false;
    const std::size_t outputPixels = static_cast<std::size_t>(outputPixels64);
    try {
        pixels.assign(outputPixels * 4u, 0u);
        for (std::size_t index = 0; index < outputPixels; ++index) pixels[index * 4u + 3u] = 255u;
    } catch (...) {
        return false;
    }

    std::uint32_t colorModeLength = 0;
    std::uint32_t resourcesLength = 0;
    std::vector<BYTE> documentIccProfile;
    if (!reader.U32(colorModeLength) || !reader.Skip(colorModeLength) || !reader.U32(resourcesLength) ||
        resourcesLength > kMaxResourceSection ||
        !ReadPsdDocumentIccResource(reader, resourcesLength, documentIccProfile)) return false;
    std::uint64_t layerMaskLength = 0;
    if (version == 1u) {
        std::uint32_t length = 0;
        if (!reader.U32(length)) return false;
        layerMaskLength = length;
    } else if (!reader.U64(layerMaskLength)) {
        return false;
    }
    if (layerMaskLength > reader.size() - std::min(reader.position(), reader.size()) ||
        !reader.Skip(layerMaskLength)) return false;
    std::uint16_t compression = 0;
    if (!reader.U16(compression) || compression > 3u) return false;

    std::size_t sourceBytes = 0u;
    if (static_cast<std::size_t>(height) > std::numeric_limits<std::size_t>::max() / rowBytes) {
        return false;
    }
    sourceBytes = rowBytes * static_cast<std::size_t>(height);
    if (static_cast<std::size_t>(channels) > std::numeric_limits<std::size_t>::max() / sourceBytes) {
        return false;
    }
    sourceBytes *= channels;

    std::vector<std::uint32_t> rleLengths;
    if (compression == 1u) {
        const std::uint64_t rowCount = static_cast<std::uint64_t>(channels) * height;
        if (rowCount == 0u || rowCount > kMaxRleRows) return false;
        try {
            rleLengths.resize(static_cast<std::size_t>(rowCount));
        } catch (...) {
            return false;
        }
        for (std::uint32_t& length : rleLengths) {
            if (version == 1u) {
                std::uint16_t value = 0;
                if (!reader.U16(value)) return false;
                length = value;
            } else if (!reader.U32(length)) {
                return false;
            }
            if (length == 0u || length > 128u * 1024u * 1024u) return false;
        }
    }

    std::vector<BYTE> zipPixels;
    if (compression >= 2u) {
        const std::uint64_t remaining = reader.size() - std::min(reader.position(), reader.size());
        if (remaining == 0u || remaining > kMaxZipCompressedBytes || remaining > SIZE_MAX) return false;
        std::vector<BYTE> compressed;
        try {
            compressed.resize(static_cast<std::size_t>(remaining));
        } catch (...) {
            return false;
        }
        if (!reader.Read(compressed.data(), compressed.size()) ||
            !InflateZlib(compressed, sourceBytes, zipPixels)) return false;
        if (compression == 3u && !ApplyZipPrediction(zipPixels, rowBytes, height, channels, depth)) {
            return false;
        }
    }

    std::vector<std::uint32_t> sourceXs;
    try {
        sourceXs.resize(outputWidth);
    } catch (...) {
        return false;
    }
    for (UINT x = 0; x < outputWidth; ++x) sourceXs[x] = SourceIndex(x, width, outputWidth);

    const std::uint16_t alphaChannel = colorMode == 4u ? 4u : (colorMode == 3u ? 3u : 1u);
    std::vector<BYTE> cmyk;
    std::vector<BYTE> alpha;
    try {
        if (colorMode == 4u) cmyk.assign(outputPixels * 4u, 0u);
        if (channels > alphaChannel) alpha.assign(outputPixels, 255u);
    } catch (...) {
        return false;
    }
    std::vector<BYTE> row;
    std::vector<BYTE> compressedRow;
    std::size_t nextTargetY = 0;
    for (std::uint16_t channel = 0; channel < channels; ++channel) {
        nextTargetY = 0;
        for (std::uint32_t sourceY = 0; sourceY < height; ++sourceY) {
            while (nextTargetY < outputHeight && SourceIndex(static_cast<UINT>(nextTargetY), height, outputHeight) < sourceY) {
                ++nextTargetY;
            }
            const std::size_t firstTargetY = nextTargetY;
            while (nextTargetY < outputHeight && SourceIndex(static_cast<UINT>(nextTargetY), height, outputHeight) == sourceY) {
                ++nextTargetY;
            }
            const bool needed = firstTargetY != nextTargetY;
            const BYTE* sourceRow = nullptr;
            if (compression == 0u) {
                if (needed) {
                    try {
                        row.resize(rowBytes);
                    } catch (...) {
                        return false;
                    }
                    if (!reader.Read(row.data(), row.size())) return false;
                    sourceRow = row.data();
                } else if (!reader.Skip(rowBytes)) {
                    return false;
                }
            } else if (compression == 1u) {
                const std::size_t lengthIndex = static_cast<std::size_t>(channel) * height + sourceY;
                const std::uint32_t compressedLength = rleLengths[lengthIndex];
                if (!needed) {
                    if (!reader.Skip(compressedLength)) return false;
                } else {
                    try {
                        compressedRow.resize(compressedLength);
                    } catch (...) {
                        return false;
                    }
                    if (!reader.Read(compressedRow.data(), compressedRow.size()) ||
                        !DecodePackBits(compressedRow, rowBytes, row)) return false;
                    sourceRow = row.data();
                }
            } else if (needed) {
                const std::size_t rowIndex = static_cast<std::size_t>(channel) * height + sourceY;
                if (rowIndex > std::numeric_limits<std::size_t>::max() / rowBytes) return false;
                const std::size_t offset = rowIndex * rowBytes;
                if (offset > zipPixels.size() || rowBytes > zipPixels.size() - offset) return false;
                sourceRow = zipPixels.data() + offset;
            }
            if (!needed || channel > alphaChannel) continue;
            for (std::size_t targetY = firstTargetY; targetY < nextTargetY; ++targetY) {
                const std::size_t outputRow = targetY * outputWidth;
                for (UINT targetX = 0; targetX < outputWidth; ++targetX) {
                    const std::size_t sourceOffset = static_cast<std::size_t>(sourceXs[targetX]) * (depth == 16u ? 2u : 1u);
                    if (!sourceRow || sourceOffset >= rowBytes) return false;
                    const BYTE sample = sourceRow[sourceOffset];
                    const std::size_t pixel = outputRow + targetX;
                    if (colorMode == 3u) {
                        if (channel == 0u) pixels[pixel * 4u + 2u] = sample;
                        else if (channel == 1u) pixels[pixel * 4u + 1u] = sample;
                        else if (channel == 2u) pixels[pixel * 4u] = sample;
                        else if (channel == 3u) {
                            pixels[pixel * 4u + 3u] = sample;
                            if (!alpha.empty()) alpha[pixel] = sample;
                        }
                    } else if (colorMode == 1u) {
                        if (channel == 0u) pixels[pixel * 4u] = pixels[pixel * 4u + 1u] = pixels[pixel * 4u + 2u] = sample;
                        else if (channel == 1u) pixels[pixel * 4u + 3u] = sample;
                    } else if (colorMode == 4u) {
                        if (channel < 4u) cmyk[pixel * 4u + channel] = static_cast<BYTE>(255u - sample);
                        else if (channel == 4u) alpha[pixel] = sample;
                    }
                }
            }
        }
    }
    if (colorMode == 3u && fasticc::icc_core::IsRgbProfile(documentIccProfile)) {
        std::vector<BYTE> rgbSource = pixels;
        for (std::size_t pixel = 0u; pixel < outputPixels; ++pixel) {
            rgbSource[pixel * 4u + 3u] = 255u;
        }
        std::vector<BYTE> transformed;
        if (TransformPixelsWithDocumentIcc(GUID_WICPixelFormat32bppBGRA,
                outputWidth, outputHeight, rgbSource, documentIccProfile, transformed)) {
            pixels = std::move(transformed);
            if (!alpha.empty()) fasticc::icc_core::ApplyAlphaPlaneToPbgra(alpha, pixels);
            return true;
        }
        // A malformed/unsupported transform is metadata failure, not image failure.
        // Keep the decoded RGB composite as the fail-soft fallback.
        if (!alpha.empty()) fasticc::icc_core::ApplyAlphaPlaneToPbgra(alpha, pixels);
        return true;
    }
    if (colorMode == 4u) {
        std::vector<BYTE> transformed;
        if (fasticc::icc_core::IsCmykProfile(documentIccProfile) &&
            TransformPixelsWithDocumentIcc(GUID_WICPixelFormat32bppCMYK,
                outputWidth, outputHeight, cmyk, documentIccProfile, transformed)) {
            pixels = std::move(transformed);
            if (!alpha.empty()) fasticc::icc_core::ApplyAlphaPlaneToPbgra(alpha, pixels);
            return true;
        }
        if (FAILED(fasticc::icc_core::ConvertCmykToSrgbFallback(
                outputWidth, outputHeight, cmyk, pixels))) return false;
        if (!alpha.empty()) {
            fasticc::icc_core::ApplyAlphaPlaneToPbgra(alpha, pixels);
        }
    } else {
        // RGB without ICC and grayscale composites are decoded straight BGRA.
        // The provider contract and CreateBitmapFromPixels consume PBGRA.
        for (std::size_t pixel = 0u; pixel < outputPixels; ++pixel) {
            BYTE* bgra = pixels.data() + pixel * 4u;
            for (std::size_t channel = 0u; channel < 3u; ++channel)
                bgra[channel] = static_cast<BYTE>((static_cast<unsigned>(bgra[channel]) * bgra[3] + 127u) / 255u);
        }
    }
    return true;
}

bool WriteStreamToTempFile(StreamReader& reader, std::uint64_t offset,
    std::uint64_t maximumBytes, const wchar_t* extension, const wchar_t* stage,
    std::wstring& path) {
    path.clear();
    CleanupAgedThumbnailTempFiles();
    const ULONGLONG tempWriteStarted = GetTickCount64();
    const std::uint64_t expectedBytes = offset < reader.size() ? reader.size() - offset : 0u;
    if (!extension || !stage || offset >= reader.size() ||
        reader.size() - offset > maximumBytes) {
        AppendAiDiagnostic(stage, L"temporary stream size is invalid; streamBytes=" +
            std::to_wstring(reader.size()) + L"; offset=" + std::to_wstring(offset));
        return false;
    }
    if (!reader.Seek(offset)) {
        AppendAiDiagnostic(stage, L"seek to temporary stream start failed");
        return false;
    }
    std::array<wchar_t, MAX_PATH + 1> tempDirectory{};
    const DWORD directoryLength = GetTempPathW(static_cast<DWORD>(tempDirectory.size()), tempDirectory.data());
    if (directoryLength == 0 || directoryLength >= tempDirectory.size()) {
        AppendAiDiagnostic(stage, L"GetTempPathW failed; win32=" +
            std::to_wstring(GetLastError()));
        return false;
    }
    std::array<wchar_t, MAX_PATH + 1> temporaryName{};
    if (GetTempFileNameW(tempDirectory.data(), L"QWP", 0, temporaryName.data()) == 0) {
        AppendAiDiagnostic(stage, L"GetTempFileNameW failed; win32=" +
            std::to_wstring(GetLastError()));
        return false;
    }
    path = temporaryName.data();
    const std::size_t extensionPosition = path.find_last_of(L'.');
    if (extensionPosition != std::wstring::npos) {
        path.replace(extensionPosition, std::wstring::npos, extension);
    }
    if (!MoveFileExW(temporaryName.data(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        const DWORD error = GetLastError();
        DeleteFileW(temporaryName.data());
        path.clear();
        AppendAiDiagnostic(stage, L"MoveFileExW to requested extension failed; win32=" +
            std::to_wstring(error));
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        DeleteFileW(path.c_str());
        path.clear();
        AppendAiDiagnostic(stage, L"CreateFileW failed; win32=" + std::to_wstring(error));
        return false;
    }
    std::vector<BYTE> buffer;
    try {
        buffer.resize(1024u * 1024u);
    } catch (...) {
        CloseHandle(file);
        DeleteFileW(path.c_str());
        path.clear();
        AppendAiDiagnostic(stage, L"buffer allocation failed");
        return false;
    }
    bool ok = true;
    while (reader.position() < reader.size()) {
        const DWORD request = static_cast<DWORD>(std::min<std::uint64_t>(buffer.size(), reader.size() - reader.position()));
        if (!reader.Read(buffer.data(), request)) {
            AppendAiDiagnostic(stage, L"stream read failed while writing temporary file");
            ok = false;
            break;
        }
        DWORD written = 0;
        if (!WriteFile(file, buffer.data(), request, &written, nullptr) || written != request) {
            AppendAiDiagnostic(stage, L"WriteFile failed; win32=" +
                std::to_wstring(GetLastError()) + L"; written=" + std::to_wstring(written) +
                L"; requested=" + std::to_wstring(request));
            ok = false;
            break;
        }
    }
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(path.c_str());
        path.clear();
    }
    AppendAiDiagnostic(stage, L"tempWriteBytes=" + std::to_wstring(ok ? expectedBytes : 0u) +
        L"; tempWriteMs=" + std::to_wstring(GetTickCount64() - tempWriteStarted) +
        L"; cleanup=" + (ok ? L"pending" : L"failed"));
    return ok;
}

bool WriteStreamToTempPdf(StreamReader& reader, std::uint64_t pdfOffset,
    std::wstring& path) {
    return WriteStreamToTempFile(reader, pdfOffset, kMaxAiPdfBytes, L".pdf",
        L"temp-pdf", path);
}

bool CreateTemporaryPath(const wchar_t* extension, std::wstring& path) {
    path.clear();
    CleanupAgedThumbnailTempFiles();
    std::array<wchar_t, MAX_PATH + 1> directory{};
    const DWORD length = GetTempPathW(static_cast<DWORD>(directory.size()), directory.data());
    if (!extension || length == 0 || length >= directory.size()) return false;
    std::array<wchar_t, MAX_PATH + 1> temporary{};
    if (GetTempFileNameW(directory.data(), L"QWA", 0, temporary.data()) == 0) return false;
    path = temporary.data();
    const std::size_t dot = path.find_last_of(L'.');
    if (dot != std::wstring::npos) path.replace(dot, std::wstring::npos, extension);
    if (!MoveFileExW(temporary.data(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temporary.data());
        path.clear();
        return false;
    }
    return true;
}

std::wstring CompanionExecutablePath(const wchar_t* executableName) {
    if (!executableName || !*executableName) return {};
    std::array<wchar_t, 32768> module{};
    const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase),
        module.data(), static_cast<DWORD>(module.size()));
    if (length == 0 || length >= module.size()) return {};
    std::wstring path(module.data(), length);
    const std::size_t separator = path.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return {};
    path.resize(separator + 1u);
    path += executableName;
    return path;
}

std::wstring AiPreviewHostPath() {
    return CompanionExecutablePath(L"QiewerAiPreviewHost.exe");
}

bool DecodeImageFile(const std::wstring& path, UINT requestedEdge, HBITMAP* result) {
    if (!result) return false;
    *result = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    bool ok = false;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || !factory) break;
        if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) break;
        if (FAILED(decoder->GetFrame(0u, &frame)) || !frame) break;
        ok = CopyWicSourceToBitmap(factory, frame, requestedEdge, result);
    } while (false);
    SafeRelease(frame);
    SafeRelease(decoder);
    SafeRelease(factory);
    return ok;
}

bool RunAiPreviewHost(const std::wstring& input, const std::wstring& output,
    UINT requestedWidth, UINT requestedHeight) {
    PreviewHostAdmission admission;
    if (!admission.acquired()) {
        AppendAiDiagnostic(L"ai-host", L"admission=timeout; queueWaitMs=" + std::to_wstring(admission.waitMs()));
        return false;
    }
    const ULONGLONG hostStarted = GetTickCount64();
    const std::wstring host = AiPreviewHostPath();
    if (host.empty() || GetFileAttributesW(host.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    const UINT width = std::clamp(requestedWidth, 32u, kMaxOutputEdge);
    const UINT height = std::clamp(requestedHeight, 32u, kMaxOutputEdge);
    const std::uint64_t memoryLimitBytes = AiPreviewProcessMemoryLimitBytes();
    fasticc::ipc::BoundedProcessLaunchOptions launchOptions{};
    launchOptions.applicationPath = host.c_str();
    launchOptions.commandLine = L"\"" + host + L"\" \"" + input + L"\" \"" + output +
        L"\" " + std::to_wstring(width) + L" " + std::to_wstring(height);
    launchOptions.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    launchOptions.enableEcoQos = true;
    launchOptions.unicodeEnvironment = true;
    launchOptions.jobLimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    launchOptions.activeProcessLimit = 1u;
    launchOptions.processMemoryLimitBytes = memoryLimitBytes;
    launchOptions.requireJobObject = true;

    fasticc::ipc::BoundedProcessHandles launched{};
    if (!fasticc::ipc::LaunchBoundedChildProcess(launchOptions, launched)) {
        return false;
    }
    const DWORD wait = WaitForSingleObject(launched.process, 8000u);
    DWORD exitCode = MAXDWORD;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(launched.process, &exitCode);
    if (wait != WAIT_OBJECT_0 && launched.process) {
        if (launched.job) TerminateJobObject(launched.job, ERROR_TIMEOUT);
        else TerminateProcess(launched.process, ERROR_TIMEOUT);
        WaitForSingleObject(launched.process, 500u);
    }
    const std::uint64_t privateBytes = ProcessPrivateBytes(launched.process);
    const bool ok = wait == WAIT_OBJECT_0 && exitCode == 0u;
    AppendAiDiagnostic(L"ai-host",
        L"admission=ok; queueWaitMs=" + std::to_wstring(admission.waitMs()) +
        L"; hostMs=" + std::to_wstring(GetTickCount64() - hostStarted) +
        L"; privateBytes=" + std::to_wstring(privateBytes) +
        L"; memoryLimitBytes=" + std::to_wstring(memoryLimitBytes) +
        L"; timeout=" + std::to_wstring(wait == WAIT_TIMEOUT ? 1 : 0) +
        L"; outputBytes=" + std::to_wstring(FileSizeOrZero(output)));
    CloseHandle(launched.thread);
    CloseHandle(launched.process);
    if (launched.job) CloseHandle(launched.job);
    return ok;
}

bool IsAiStream(StreamReader& reader) {
    std::array<char, 12> signature{};
    return reader.Seek(0) && reader.Read(signature.data(), signature.size()) &&
        (std::memcmp(signature.data(), "%PDF-", 5u) == 0 ||
            std::memcmp(signature.data(), "%!PS-Adobe", 10u) == 0);
}

bool DecodeAiNativePreview(StreamReader& reader, UINT requestedEdge, HBITMAP* result) {
    if (!result) return false;
    *result = nullptr;
    UINT targetWidth = std::clamp(requestedEdge, 32u, kMaxOutputEdge);
    UINT targetHeight = targetWidth;
    std::uint64_t pdfOffset = 0u;
    if (FindMarker(reader, "%PDF-", 8ull * 1024ull * 1024ull, pdfOffset) == MarkerSearchResult::Found) {
        const auto geometry = ReadFirstPdfPageGeometry(reader, pdfOffset);
        if (geometry && geometry->base.valid()) {
            const double width = geometry->base.right - geometry->base.left;
            const double height = geometry->base.top - geometry->base.bottom;
            if (width > 0.0 && height > 0.0) {
                if (width >= height) {
                    targetHeight = std::max(32u, static_cast<UINT>(std::lround(
                        static_cast<double>(targetWidth) * height / width)));
                } else {
                    targetWidth = std::max(32u, static_cast<UINT>(std::lround(
                        static_cast<double>(targetHeight) * width / height)));
                }
            }
        }
    }
    reader.Seek(0u);
    std::wstring input;
    std::wstring output;
    if (!WriteStreamToTempFile(reader, 0u, kMaxAiPdfBytes, L".ai",
        L"native-ai", input) || !CreateTemporaryPath(L".bmp", output)) {
        if (!input.empty()) DeleteFileW(input.c_str());
        if (!output.empty()) DeleteFileW(output.c_str());
        return false;
    }
    const bool rendered = RunAiPreviewHost(input, output, targetWidth, targetHeight);
    const bool decoded = rendered && DecodeImageFile(output, requestedEdge, result);
    const bool inputDeleted = DeleteFileW(input.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND;
    const bool outputDeleted = DeleteFileW(output.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND;
    AppendAiDiagnostic(L"native-ai", L"cleanupInput=" + std::to_wstring(inputDeleted ? 1 : 0) +
        L"; cleanupOutput=" + std::to_wstring(outputDeleted ? 1 : 0));
    if (!decoded) AppendAiDiagnostic(L"native-ai", L"isolated AI preview host failed");
    return decoded;
}

bool RenderPdfFirstPageWithWindowsDataPdf(const std::wstring& path, UINT requestedEdge,
    const std::optional<PdfPageGeometry>& pageGeometry, HBITMAP* result) noexcept {
    if (!result) return false;
    *result = nullptr;
    const HRESULT runtimeResult = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(runtimeResult) && runtimeResult != RPC_E_CHANGED_MODE) {
        AppendAiDiagnostic(L"windows-data-pdf", L"RoInitialize failed; hr=" +
            HexValue(static_cast<unsigned long>(runtimeResult)));
        return false;
    }
    const bool uninitializeRuntime = runtimeResult == S_OK || runtimeResult == S_FALSE;
    bool ok = false;
    try {
        winrt::Windows::Storage::Streams::IRandomAccessStream input{nullptr};
        HRESULT streamResult = CreateRandomAccessStreamOnFile(path.c_str(), 0u,
            winrt::guid_of<winrt::Windows::Storage::Streams::IRandomAccessStream>(),
            winrt::put_abi(input));
        if (FAILED(streamResult) || !input) {
            AppendAiDiagnostic(L"windows-data-pdf", L"CreateRandomAccessStreamOnFile failed; hr=" +
                HexValue(static_cast<unsigned long>(streamResult)));
        } else {
            const auto load = winrt::Windows::Data::Pdf::PdfDocument::LoadFromStreamAsync(input);
            HRESULT loadResult = WaitForWinRtOperation(load, kPdfLoadTimeoutMs);
            if (SUCCEEDED(loadResult)) {
                const auto document = load.GetResults();
                if (document && document.PageCount() > 0u) {
                    const auto page = document.GetPage(0u);
                    const auto pageSize = page.Size();
                    if (pageSize.Width > 0.0f && pageSize.Height > 0.0f) {
                        const UINT edge = std::clamp(requestedEdge, 1u, kMaxOutputEdge);
                        double sourceWidth = pageSize.Width;
                        double sourceHeight = pageSize.Height;
                        std::optional<winrt::Windows::Foundation::Rect> sourceRect;
                        if (pageGeometry && pageGeometry->base.valid() && pageGeometry->art.valid()) {
                            const double baseWidth = pageGeometry->base.right - pageGeometry->base.left;
                            const double baseHeight = pageGeometry->base.top - pageGeometry->base.bottom;
                            if (baseWidth > 0.0 && baseHeight > 0.0) {
                                const double scaleX = static_cast<double>(pageSize.Width) / baseWidth;
                                const double scaleY = static_cast<double>(pageSize.Height) / baseHeight;
                                const double x = (pageGeometry->art.left - pageGeometry->base.left) * scaleX;
                                const double y = (pageGeometry->base.top - pageGeometry->art.top) * scaleY;
                                const double w = (pageGeometry->art.right - pageGeometry->art.left) * scaleX;
                                const double h = (pageGeometry->art.top - pageGeometry->art.bottom) * scaleY;
                                if (x >= -0.5 && y >= -0.5 && w > 0.5 && h > 0.5 &&
                                    x + w <= static_cast<double>(pageSize.Width) + 0.5 &&
                                    y + h <= static_cast<double>(pageSize.Height) + 0.5) {
                                    const double clampedX = std::max(0.0, x);
                                    const double clampedY = std::max(0.0, y);
                                    const double clampedW = std::min(w, std::max(0.0, static_cast<double>(pageSize.Width) - clampedX));
                                    const double clampedH = std::min(h, std::max(0.0, static_cast<double>(pageSize.Height) - clampedY));
                                    if (clampedW > 0.5 && clampedH > 0.5) {
                                        sourceRect = winrt::Windows::Foundation::Rect{
                                            static_cast<float>(clampedX),
                                            static_cast<float>(clampedY),
                                            static_cast<float>(clampedW),
                                            static_cast<float>(clampedH)};
                                        sourceWidth = clampedW;
                                        sourceHeight = clampedH;
                                    }
                                }
                            }
                        }
                        UINT width = edge;
                        UINT height = edge;
                        if (sourceWidth >= sourceHeight) {
                            height = std::max(1u, static_cast<UINT>(std::lround(
                                static_cast<double>(edge) * sourceHeight / sourceWidth)));
                        } else {
                            width = std::max(1u, static_cast<UINT>(std::lround(
                                static_cast<double>(edge) * sourceWidth / sourceHeight)));
                        }
                        winrt::Windows::Storage::Streams::InMemoryRandomAccessStream rendered;
                        winrt::Windows::Data::Pdf::PdfPageRenderOptions options;
                        if (sourceRect) options.SourceRect(*sourceRect);
                        options.DestinationWidth(width);
                        options.DestinationHeight(height);
                        const auto render = page.RenderToStreamAsync(rendered, options);
                        const HRESULT renderResult = WaitForWinRtOperation(render, kPdfRenderTimeoutMs);
                        if (SUCCEEDED(renderResult)) {
                            render.GetResults();
                            rendered.Seek(0u);
                            IStream* stream = nullptr;
                            IWICImagingFactory* factory = nullptr;
                            IWICBitmapDecoder* decoder = nullptr;
                            IWICBitmapFrameDecode* frame = nullptr;
                            const HRESULT bridgeResult = CreateStreamOverRandomAccessStream(
                                winrt::get_unknown(rendered), IID_PPV_ARGS(&stream));
                            const HRESULT factoryResult = CoCreateInstance(CLSID_WICImagingFactory,
                                nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                            if (SUCCEEDED(bridgeResult) && stream && SUCCEEDED(factoryResult) && factory &&
                                SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr,
                                    WICDecodeMetadataCacheOnLoad, &decoder)) && decoder &&
                                SUCCEEDED(decoder->GetFrame(0u, &frame)) && frame) {
                                ok = CopyWicSourceToBitmap(factory, frame, edge, result);
                            }
                            SafeRelease(frame);
                            SafeRelease(decoder);
                            SafeRelease(factory);
                            SafeRelease(stream);
                            if (!ok) AppendAiDiagnostic(L"windows-data-pdf", L"WIC decode of rendered first page failed");
                        } else {
                            AppendAiDiagnostic(L"windows-data-pdf", L"RenderToStreamAsync failed; hr=" +
                                HexValue(static_cast<unsigned long>(renderResult)));
                        }
                        page.Close();
                    }
                }
            } else {
                AppendAiDiagnostic(L"windows-data-pdf", L"LoadFromStreamAsync failed; hr=" +
                    HexValue(static_cast<unsigned long>(loadResult)));
            }
        }
    } catch (const winrt::hresult_error& error) {
        AppendAiDiagnostic(L"windows-data-pdf", L"Windows.Data.Pdf failed; hr=" +
            HexValue(static_cast<unsigned long>(error.code())));
    } catch (...) {
        AppendAiDiagnostic(L"windows-data-pdf", L"unexpected Windows.Data.Pdf failure");
    }
    if (uninitializeRuntime) RoUninitialize();
    return ok;
}

bool DecodeAiPdfThumbnail(StreamReader& reader, UINT requestedEdge, HBITMAP* result) {
    std::uint64_t pdfOffset = 0;
    const MarkerSearchResult marker = FindMarker(reader, "%PDF-", 8ull * 1024ull * 1024ull,
        pdfOffset);
    if (marker != MarkerSearchResult::Found) {
        AppendAiDiagnostic(L"pdf-compatible", marker == MarkerSearchResult::Missing
            ? L"%PDF- marker not found in first 8 MiB; AI may have no PDF Compatible content"
            : L"stream scan failed while searching for %PDF-");
        return false;
    }
    const std::optional<PdfPageGeometry> pageGeometry = ReadFirstPdfPageGeometry(reader, pdfOffset);
    std::wstring temporaryPath;
    if (!WriteStreamToTempPdf(reader, pdfOffset, temporaryPath)) return false;
    // Keep Explorer thumbnail generation bounded and deterministic. Calling the
    // system PDF thumbnail handler here would nest another shell provider in-process
    // with no cancellation contract, allowing one malformed AI to stall Explorer.
    bool ok = RenderPdfFirstPageWithWindowsDataPdf(temporaryPath, requestedEdge, pageGeometry, result);
    if (ok && result && *result && !BitmapHasVisibleContent(*result)) {
        DeleteObject(*result);
        *result = nullptr;
        ok = false;
        AppendAiDiagnostic(L"pdf-compatible",
            L"PDF-compatible first page is visually empty; falling back to isolated Illustrator preview");
    }
    if (!DeleteFileW(temporaryPath.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        AppendAiDiagnostic(L"temp-pdf", L"DeleteFileW cleanup failed; win32=" +
            std::to_wstring(GetLastError()));
    }
    return ok;
}

HRESULT WriteRegistryString(HKEY root, const std::wstring& keyPath, const wchar_t* valueName,
    const wchar_t* value) noexcept {
    if (!value) return E_INVALIDARG;
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(root, keyPath.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return HRESULT_FROM_WIN32(created);
    const DWORD bytes = static_cast<DWORD>((wcslen(value) + 1u) * sizeof(wchar_t));
    const LSTATUS status = RegSetValueExW(key, valueName, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value), bytes);
    RegCloseKey(key);
    return status == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(status);
}

std::wstring CurrentModulePath() noexcept {
    wchar_t modulePath[32768]{};
    const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase),
        modulePath, static_cast<DWORD>(std::size(modulePath)));
    if (length == 0u || length >= std::size(modulePath)) return {};
    return std::wstring(modulePath, length);
}

HRESULT DeleteRegistryStringValueIfOwned(HKEY root, const std::wstring& keyPath,
    const wchar_t* valueName, const std::wstring& expected,
    bool* matched = nullptr, bool removeValue = true) noexcept {
    if (matched) *matched = false;
    if (expected.empty()) return S_OK;
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(root, keyPath.c_str(), 0,
        KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return S_OK;
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);

    DWORD type = 0u;
    DWORD bytes = 0u;
    LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes);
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
    status = RegQueryValueExW(key, valueName, nullptr, &type,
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

    const LSTATUS deleted = RegDeleteValueW(key, valueName);
    RegCloseKey(key);
    if (deleted == ERROR_SUCCESS || deleted == ERROR_FILE_NOT_FOUND) return S_OK;
    return HRESULT_FROM_WIN32(deleted);
}

HRESULT DeleteOwnedComClass(HKEY root, const wchar_t* classKey,
    const wchar_t* description, const wchar_t* versionValueName) noexcept {
    const std::wstring modulePath = CurrentModulePath();
    if (modulePath.empty()) return S_OK;
    const std::wstring inproc = std::wstring(classKey) + L"\\InprocServer32";
    bool moduleOwned = false;
    HRESULT current = DeleteRegistryStringValueIfOwned(
        root, inproc, nullptr, modulePath, &moduleOwned, false);
    if (FAILED(current) || !moduleOwned) return current;

    HRESULT result = DeleteRegistryStringValueIfOwned(
        root, classKey, nullptr, description ? description : L"");
    current = DeleteRegistryStringValueIfOwned(root, inproc, L"ThreadingModel", L"Apartment");
    if (SUCCEEDED(result) && FAILED(current)) result = current;
    current = DeleteRegistryStringValueIfOwned(root, inproc, versionValueName, kVersion);
    if (SUCCEEDED(result) && FAILED(current)) result = current;
    if (FAILED(result)) return result;
    // Remove the module default only after the other known Qiewer fields.
    current = DeleteRegistryStringValueIfOwned(root, inproc, nullptr, modulePath);
    if (SUCCEEDED(result) && FAILED(current)) result = current;
    return result;
}

HRESULT RegisterComClass(const wchar_t* classKey, const wchar_t* description,
    const wchar_t* versionValueName) noexcept {
    if (!classKey || !description || !versionValueName) return E_INVALIDARG;
    wchar_t modulePath[32768]{};
    const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), modulePath,
        static_cast<DWORD>(std::size(modulePath)));
    if (length == 0 || length >= std::size(modulePath)) {
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    const wchar_t threading[] = L"Apartment";
    HRESULT result = WriteRegistryString(HKEY_LOCAL_MACHINE, classKey, nullptr, description);
    if (FAILED(result)) return result;
    result = WriteRegistryString(HKEY_LOCAL_MACHINE,
        std::wstring(classKey) + L"\\InprocServer32", nullptr, modulePath);
    if (FAILED(result)) return result;
    result = WriteRegistryString(HKEY_LOCAL_MACHINE,
        std::wstring(classKey) + L"\\InprocServer32", L"ThreadingModel", threading);
    if (FAILED(result)) return result;
    return WriteRegistryString(HKEY_LOCAL_MACHINE,
        std::wstring(classKey) + L"\\InprocServer32", versionValueName, kVersion);
}


std::wstring UppercaseExtensionLabel(const std::wstring& path) {
    try {
        std::wstring extension = std::filesystem::path(path).extension().wstring();
        if (!extension.empty() && extension.front() == L'.') extension.erase(extension.begin());
        std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t value) {
            return static_cast<wchar_t>(towupper(value));
        });
        return extension;
    } catch (...) {
        return {};
    }
}

bool IsQiewerModelThumbnailExtension(const std::wstring& label) noexcept;

const wchar_t* ModelExtensionForLabel(const std::wstring& label) noexcept {
    if (_wcsicmp(label.c_str(), L"FBX") == 0) return L".fbx";
    if (_wcsicmp(label.c_str(), L"OBJ") == 0) return L".obj";
    if (_wcsicmp(label.c_str(), L"STL") == 0) return L".stl";
    if (_wcsicmp(label.c_str(), L"GLB") == 0) return L".glb";
    if (_wcsicmp(label.c_str(), L"GLTF") == 0) return L".gltf";
    return nullptr;
}

std::wstring DetectModelStreamFormat(IStream* stream) noexcept {
    if (!stream) return {};
    try {
        STATSTG stat{};
        if (SUCCEEDED(stream->Stat(&stat, STATFLAG_DEFAULT))) {
            std::wstring label;
            if (stat.pwcsName) label = UppercaseExtensionLabel(stat.pwcsName);
            CoTaskMemFree(stat.pwcsName);
            if (IsQiewerModelThumbnailExtension(label)) return label;
        }

        StreamReader reader(stream);
        if (!reader.valid() || reader.size() == 0u || reader.size() > kMaxModelStreamBytes ||
            !reader.Seek(0u)) return {};
        const std::size_t prefixBytes = static_cast<std::size_t>(
            std::min<std::uint64_t>(reader.size(), 64ull * 1024ull));
        std::vector<BYTE> prefix(prefixBytes);
        if (!reader.Read(prefix.data(), prefix.size())) return {};
        reader.Seek(0u);

        const std::string_view bytes(reinterpret_cast<const char*>(prefix.data()), prefix.size());
        if (bytes.size() >= 18u && bytes.substr(0u, 18u) == "Kaydara FBX Binary") return L"FBX";
        if (bytes.find("FBXHeaderExtension") != std::string_view::npos) return L"FBX";
        if (bytes.size() >= 4u && bytes.substr(0u, 4u) == "glTF") return L"GLB";

        std::size_t textStart = 0u;
        if (bytes.size() >= 3u && static_cast<BYTE>(bytes[0]) == 0xEFu &&
            static_cast<BYTE>(bytes[1]) == 0xBBu && static_cast<BYTE>(bytes[2]) == 0xBFu) {
            textStart = 3u;
        }
        while (textStart < bytes.size() &&
            (bytes[textStart] == ' ' || bytes[textStart] == '\t' ||
             bytes[textStart] == '\r' || bytes[textStart] == '\n')) ++textStart;
        if (textStart < bytes.size() && bytes[textStart] == '{' &&
            bytes.find("\"asset\"", textStart) != std::string_view::npos) return L"GLTF";
        if (bytes.size() - textStart >= 5u && bytes.substr(textStart, 5u) == "solid" &&
            bytes.find("facet", textStart) != std::string_view::npos &&
            bytes.find("vertex", textStart) != std::string_view::npos) return L"STL";
        if (reader.size() >= 84u && prefix.size() >= 84u) {
            std::uint32_t triangleCount = 0u;
            std::memcpy(&triangleCount, prefix.data() + 80u, sizeof(triangleCount));
            if (84ull + static_cast<std::uint64_t>(triangleCount) * 50ull == reader.size()) {
                return L"STL";
            }
        }
        const bool hasVertex = (bytes.size() >= 2u && bytes.substr(0u, 2u) == "v ") ||
            bytes.find("\nv ") != std::string_view::npos;
        const bool hasFace = (bytes.size() >= 2u && bytes.substr(0u, 2u) == "f ") ||
            bytes.find("\nf ") != std::string_view::npos;
        if (hasVertex && hasFace) return L"OBJ";
    } catch (...) {
        return {};
    }
    return {};
}

bool RunModelPreviewHost(const std::wstring& input, const std::wstring& output,
    UINT requestedEdge) {
    PreviewHostAdmission admission;
    if (!admission.acquired()) {
        AppendAiDiagnostic(L"model-host", L"admission=timeout; queueWaitMs=" + std::to_wstring(admission.waitMs()));
        return false;
    }
    const ULONGLONG hostStarted = GetTickCount64();
    const std::wstring host = CompanionExecutablePath(L"QiewerModelPreviewHost.exe");
    if (host.empty() || GetFileAttributesW(host.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    const UINT edge = std::clamp(requestedEdge, 32u, std::min(kMaxOutputEdge, 1024u));
    fasticc::ipc::BoundedProcessLaunchOptions launchOptions{};
    launchOptions.applicationPath = host.c_str();
    launchOptions.commandLine = L"\"" + host + L"\" \"" + input + L"\" \"" + output +
        L"\" " + std::to_wstring(edge);
    launchOptions.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    launchOptions.enableEcoQos = true;
    launchOptions.unicodeEnvironment = true;
    launchOptions.jobLimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    launchOptions.activeProcessLimit = 1u;
    // Explorer thumbnail providers must stay bounded even for adversarial/huge models.
    launchOptions.processMemoryLimitBytes = fasticc::ipc::kModelPreviewHostMemoryLimitBytes;
    launchOptions.requireJobObject = true;

    fasticc::ipc::BoundedProcessHandles launched{};
    if (!fasticc::ipc::LaunchBoundedChildProcess(launchOptions, launched)) {
        return false;
    }
    const DWORD wait = WaitForSingleObject(launched.process, 5000u);
    DWORD exitCode = MAXDWORD;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(launched.process, &exitCode);
    if (wait != WAIT_OBJECT_0) {
        if (launched.job) TerminateJobObject(launched.job, ERROR_TIMEOUT);
        else TerminateProcess(launched.process, ERROR_TIMEOUT);
        WaitForSingleObject(launched.process, 500u);
    }
    const std::uint64_t privateBytes = ProcessPrivateBytes(launched.process);
    const bool ok = wait == WAIT_OBJECT_0 && exitCode == 0u;
    AppendAiDiagnostic(L"model-host",
        L"admission=ok; queueWaitMs=" + std::to_wstring(admission.waitMs()) +
        L"; hostMs=" + std::to_wstring(GetTickCount64() - hostStarted) +
        L"; privateBytes=" + std::to_wstring(privateBytes) +
        L"; timeout=" + std::to_wstring(wait == WAIT_TIMEOUT ? 1 : 0) +
        L"; outputBytes=" + std::to_wstring(FileSizeOrZero(output)));
    CloseHandle(launched.thread);
    CloseHandle(launched.process);
    if (launched.job) CloseHandle(launched.job);
    return ok;
}

bool DrawModelFormatBadge(HBITMAP* bitmap, const std::wstring& formatLabel) noexcept {
    return bitmap && *bitmap && fasticc::thumbnail_badge::Draw(*bitmap, formatLabel);
}

bool DrawStableProviderFormatBadge(HBITMAP* bitmap, const std::wstring& formatLabel) noexcept {
    const std::wstring label =
        fasticc::thumbnail_badge_policy::BakedBadgeLabelForFormatLabel(formatLabel);
    return label.empty() || DrawModelFormatBadge(bitmap, label);
}

HBITMAP CreateRenderedModelThumbnail(const std::wstring& sourcePath, UINT requestedEdge,
    const std::wstring& formatLabel) noexcept {
    if (sourcePath.empty() || !IsQiewerModelThumbnailExtension(formatLabel)) return nullptr;
    std::wstring output;
    if (!CreateTemporaryPath(L".bmp", output)) return nullptr;
    HBITMAP bitmap = nullptr;
    const bool rendered = RunModelPreviewHost(sourcePath, output, requestedEdge);
    if (rendered) DecodeImageFile(output, requestedEdge, &bitmap);
    const bool outputDeleted = DeleteFileW(output.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND;
    AppendAiDiagnostic(L"model-temp", L"cleanupOutput=" + std::to_wstring(outputDeleted ? 1 : 0));
    if (bitmap) DrawModelFormatBadge(&bitmap, formatLabel);
    return bitmap;
}

HBITMAP CreateRenderedModelThumbnailFromStream(IStream* stream, UINT requestedEdge,
    const std::wstring& formatLabel) noexcept {
    const wchar_t* extension = ModelExtensionForLabel(formatLabel);
    if (!stream || !extension || requestedEdge == 0u) return nullptr;
    StreamReader reader(stream);
    if (!reader.valid() || reader.size() == 0u || reader.size() > kMaxModelStreamBytes) {
        return nullptr;
    }
    std::wstring input;
    if (!WriteStreamToTempFile(reader, 0u, kMaxModelStreamBytes, extension,
        L"temp-model", input)) return nullptr;
    HBITMAP bitmap = CreateRenderedModelThumbnail(input, requestedEdge, formatLabel);
    const bool inputDeleted = DeleteFileW(input.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND;
    AppendAiDiagnostic(L"model-temp", L"cleanupInput=" + std::to_wstring(inputDeleted ? 1 : 0));
    return bitmap;
}

bool IsQiewerModelThumbnailExtension(const std::wstring& label) noexcept {
    return _wcsicmp(label.c_str(), L"FBX") == 0 || _wcsicmp(label.c_str(), L"OBJ") == 0 ||
        _wcsicmp(label.c_str(), L"STL") == 0 || _wcsicmp(label.c_str(), L"GLB") == 0 ||
        _wcsicmp(label.c_str(), L"GLTF") == 0;
}

HBITMAP CreateModelFormatThumbnail(UINT requestedEdge, const std::wstring& formatLabel) noexcept {
    if (requestedEdge == 0u || !IsQiewerModelThumbnailExtension(formatLabel)) return nullptr;
    const UINT edge = std::clamp(requestedEdge, 1u, kMaxOutputEdge);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(edge);
    info.bmiHeader.biHeight = -static_cast<LONG>(edge);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        DeleteObject(bitmap);
        return nullptr;
    }
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const int size = static_cast<int>(edge);
    std::memset(bits, 0, static_cast<std::size_t>(edge) * edge * 4u);

    // A failed/timeout model render must never masquerade as the model itself.
    // Keep the fallback deliberately neutral; valid assets are rendered by the
    // out-of-process model preview host and receive only the small format badge.
    const int inset = std::max(2, size / 28);
    HPEN border = CreatePen(PS_SOLID, std::max(1, size / 110), RGB(205, 205, 205));
    HGDIOBJ oldPen = SelectObject(dc, border);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, inset, inset, size - inset, size - inset,
        std::max(5, size / 16), std::max(5, size / 16));

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(165, 165, 165));
    const int fontHeight = std::clamp(size * 18 / 100, 10, 34);
    HFONT font = CreateFontW(-fontHeight, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    RECT labelRect{inset, inset, size - inset, size - inset};
    DrawTextW(dc, L"3D", 2, &labelRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(dc, oldFont);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBitmap);
    DeleteObject(font);
    DeleteObject(border);
    DeleteDC(dc);

    auto* pixels = static_cast<BYTE*>(bits);
    const std::size_t pixelCount = static_cast<std::size_t>(edge) * edge;
    for (std::size_t index = 0u; index < pixelCount; ++index) {
        BYTE* pixel = pixels + index * 4u;
        if (pixel[0] != 0u || pixel[1] != 0u || pixel[2] != 0u) pixel[3] = 255u;
    }
    DrawModelFormatBadge(&bitmap, formatLabel);
    return bitmap;
}

HRESULT RegisterClass() noexcept {
    HRESULT result = RegisterComClass(kClassKey, L"Qiewer Thumbnail Provider",
        L"QiewerThumbnailVersion");
    if (FAILED(result)) return result;
    result = RegisterComClass(kIconClassKey, L"Qiewer Image Icon Handler",
        L"QiewerIconHandlerVersion");
    if (FAILED(result)) return result;
    result = RegisterComClass(kModelThumbnailClassKey, L"Qiewer 3D Model Thumbnail Provider",
        L"QiewerModelThumbnailVersion");
    if (FAILED(result)) return result;
    result = RegisterComClass(kCompareDropClassKey, L"Qiewer Compare Drop Target",
        L"QiewerCompareDropVersion");
    if (FAILED(result)) return result;
    result = RegisterComClass(kFormatConversionDropClassKey,
        L"Qiewer Format Conversion Drop Target", L"QiewerFormatConversionDropVersion");
    if (FAILED(result)) return result;
    return RegisterComClass(kExportImageDropClassKey,
        L"Qiewer Export Image Drop Target", L"QiewerExportImageDropVersion");
}

HRESULT DeleteComClass(const wchar_t* classKey, const wchar_t* description,
    const wchar_t* versionValueName) noexcept {
    HRESULT result = DeleteOwnedComClass(
        HKEY_LOCAL_MACHINE, classKey, description, versionValueName);
    const HRESULT userResult = DeleteOwnedComClass(
        HKEY_CURRENT_USER, classKey, description, versionValueName);
    if (FAILED(result)) return result;
    return userResult;
}

HRESULT UnregisterClass() noexcept {
    const HRESULT thumbnail = DeleteComClass(kClassKey, L"Qiewer Thumbnail Provider",
        L"QiewerThumbnailVersion");
    const HRESULT icon = DeleteComClass(kIconClassKey, L"Qiewer Image Icon Handler",
        L"QiewerIconHandlerVersion");
    const HRESULT modelThumbnail = DeleteComClass(kModelThumbnailClassKey,
        L"Qiewer 3D Model Thumbnail Provider", L"QiewerModelThumbnailVersion");
    const HRESULT compare = DeleteComClass(kCompareDropClassKey,
        L"Qiewer Compare Drop Target", L"QiewerCompareDropVersion");
    const HRESULT formatConversion = DeleteComClass(kFormatConversionDropClassKey,
        L"Qiewer Format Conversion Drop Target", L"QiewerFormatConversionDropVersion");
    const HRESULT exportImage = DeleteComClass(kExportImageDropClassKey,
        L"Qiewer Export Image Drop Target", L"QiewerExportImageDropVersion");
    if (FAILED(thumbnail)) return thumbnail;
    if (FAILED(icon)) return icon;
    if (FAILED(modelThumbnail)) return modelThumbnail;
    if (FAILED(compare)) return compare;
    if (FAILED(formatConversion)) return formatConversion;
    return exportImage;
}

std::atomic<ULONG> gServerLocks{0};
std::atomic<ULONG> gObjectCount{0};

class QiewerThumbnailProvider final : public IThumbnailProvider,
    public IInitializeWithStream, public IInitializeWithFile {
public:
    QiewerThumbnailProvider() noexcept { ++gObjectCount; }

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
        const ULONG references = --references_;
        if (references == 0) delete this;
        return references;
    }

    HRESULT STDMETHODCALLTYPE Initialize(IStream* stream, DWORD) noexcept override {
        try {
            if (!stream) {
                AppendAiDiagnostic(L"stream", L"Initialize received a null stream");
                return E_INVALIDARG;
            }
            if (stream_ || !filePath_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
            StreamReader reader(stream);
            if (!reader.valid()) {
                AppendAiDiagnostic(L"stream", L"input stream is invalid or exceeds provider limit");
                return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
            }
            STATSTG stat{};
            if (SUCCEEDED(stream->Stat(&stat, STATFLAG_DEFAULT))) {
                if (stat.pwcsName) {
                    formatLabel_ = UppercaseExtensionLabel(stat.pwcsName);
                    CoTaskMemFree(stat.pwcsName);
                }
            }
            if (formatLabel_.empty()) {
                formatLabel_ = fasticc::ThumbnailFormatLabel(
                    fasticc::SniffThumbnailStreamFormat(stream));
            }
            stream_ = stream;
            stream_->AddRef();
            return S_OK;
        } catch (...) {
            AppendAiDiagnostic(L"provider", L"unexpected exception during Initialize");
            return E_UNEXPECTED;
        }
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR filePath, DWORD) noexcept override {
        if (!filePath || !*filePath) return E_INVALIDARG;
        if (stream_ || !filePath_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        try {
            filePath_ = filePath;
            formatLabel_ = UppercaseExtensionLabel(filePath_);
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT STDMETHODCALLTYPE GetThumbnail(UINT cx, HBITMAP* bitmap, WTS_ALPHATYPE* alphaType) noexcept override {
        if (!bitmap || !alphaType) return E_POINTER;
        *bitmap = nullptr;
        *alphaType = WTSAT_ARGB;
        try {
            if ((filePath_.empty() && !stream_) || cx == 0) return E_INVALIDARG;
            const auto acceptThumbnailResult = [&]() noexcept -> HRESULT {
                // Every successful provider path must return a real bitmap with
                // non-zero dimensions. Parsers/decoders may report success
                // while yielding an empty result; normalize that to a durable
                // failure and never hand Explorer a zero-size handle.
                if (!BitmapHasNonZeroDimensions(*bitmap)) {
                    if (*bitmap) DeleteObject(*bitmap);
                    *bitmap = nullptr;
                    return WINCODEC_ERR_BADIMAGE;
                }
                (void)DrawStableProviderFormatBadge(bitmap, formatLabel_);
                return S_OK;
            };
            if (!filePath_.empty() && !stream_) {
                if (_wcsicmp(formatLabel_.c_str(), L"PDF") == 0) {
                    if (RenderPdfFirstPageWithWindowsDataPdf(filePath_, cx, std::nullopt, bitmap) && *bitmap) {
                        return acceptThumbnailResult();
                    }
                    return WINCODEC_ERR_BADIMAGE;
                }
                IStream* fileStream = nullptr;
                if (FAILED(SHCreateStreamOnFileEx(filePath_.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
                        FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &fileStream)) || !fileStream) {
                    return E_FAIL;
                }
                stream_ = fileStream;
            }
            StreamReader reader(stream_);
            if (!reader.valid()) {
                AppendAiDiagnostic(L"stream", L"input stream became invalid before GetThumbnail");
                return E_FAIL;
            }
            const std::uint64_t originalPosition = reader.position();
            std::vector<BYTE> preview;
            if (ExtractPsdPreview(reader, preview) && DecodeJpegBytes(preview, cx, bitmap)) {
                return acceptThumbnailResult();
            }
            reader.Seek(originalPosition);
            std::vector<BYTE> pixels;
            UINT width = 0;
            UINT height = 0;
            if (DecodePsdComposite(reader, cx, pixels, width, height) &&
                CreateBgraBitmap(pixels, width, height, bitmap)) {
                return acceptThumbnailResult();
            }
            // Illustrator files commonly embed an XMP JPEG preview generated by
            // Illustrator itself. It represents the complete artwork view and is more
            // reliable than ArtBox/CropBox metadata for files whose artwork sits partly
            // outside the artboard (qiwer_logo2.ai is one such real-world case).
            const bool isExplicitPdf = _wcsicmp(formatLabel_.c_str(), L"PDF") == 0;
            if (!isExplicitPdf) {
                reader.Seek(0);
                if (IsAiStream(reader)) {
                    reader.Seek(0);
                    std::vector<BYTE> aiXmpPreview;
                    if (ExtractAiXmpThumbnail(reader, aiXmpPreview) &&
                        DecodeJpegBytes(aiXmpPreview, cx, bitmap) && *bitmap &&
                        BitmapHasVisibleContent(*bitmap)) {
                        AppendAiDiagnostic(L"xmp-preview", L"used embedded Illustrator XMP thumbnail");
                        return acceptThumbnailResult();
                    }
                    if (*bitmap) {
                        DeleteObject(*bitmap);
                        *bitmap = nullptr;
                    }
                }
            }
            // If the file has no usable embedded preview, prefer the PDF-compatible
            // page for deterministic geometry, then fall back to the isolated native
            // Illustrator preview host.
            reader.Seek(0);
            std::uint64_t aiPdfOffset = 0u;
            const MarkerSearchResult aiPdfMarker = FindMarker(
                reader, "%PDF-", 8ull * 1024ull * 1024ull, aiPdfOffset);
            reader.Seek(0);
            if (aiPdfMarker == MarkerSearchResult::Found) {
                // Prefer the deterministic PDF page when it really contains visible
                // artwork. Some Illustrator files keep only page geometry in the PDF
                // compatibility section and store the actual artwork in private AI data;
                // for those, use the isolated Illustrator preview host with the PDF
                // artboard ratio instead of returning a blank or 3x3-cropped thumbnail.
                if (DecodeAiPdfThumbnail(reader, cx, bitmap)) {
                    return acceptThumbnailResult();
                }
                if (!isExplicitPdf) {
                    reader.Seek(0);
                    if (DecodeAiNativePreview(reader, cx, bitmap)) {
                        return acceptThumbnailResult();
                    }
                }
                return WINCODEC_ERR_BADIMAGE;
            }
            reader.Seek(0);
            if (!isExplicitPdf && IsAiStream(reader)) {
                reader.Seek(0);
                if (DecodeAiNativePreview(reader, cx, bitmap)) {
                    return acceptThumbnailResult();
                }
            }
            return WINCODEC_ERR_BADIMAGE;
        } catch (...) {
            AppendAiDiagnostic(L"provider", L"unexpected exception during GetThumbnail");
            if (*bitmap) {
                DeleteObject(*bitmap);
                *bitmap = nullptr;
            }
            return E_UNEXPECTED;
        }
    }

private:
    ~QiewerThumbnailProvider() {
        SafeRelease(stream_);
        --gObjectCount;
    }

    std::atomic<ULONG> references_{1};
    IStream* stream_ = nullptr;
    std::wstring filePath_;
    std::wstring formatLabel_;
};

HRESULT GetSystemImageFileIconLocation(std::wstring& path, int& index) noexcept {
    path.clear();
    index = 0;
    SHSTOCKICONINFO stock{};
    stock.cbSize = sizeof(stock);
    const HRESULT hr = SHGetStockIconInfo(SIID_IMAGEFILES, SHGSI_ICONLOCATION, &stock);
    if (FAILED(hr) || stock.szPath[0] == L'\0') return FAILED(hr) ? hr : E_FAIL;
    try {
        path.assign(stock.szPath);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
    index = stock.iIcon;
    return S_OK;
}


class QiewerModelThumbnailProvider final : public IThumbnailProvider,
    public IInitializeWithStream, public IInitializeWithFile {
public:
    QiewerModelThumbnailProvider() noexcept { ++gObjectCount; }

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
        const ULONG references = --references_;
        if (references == 0u) delete this;
        return references;
    }

    HRESULT STDMETHODCALLTYPE Initialize(IStream* stream, DWORD) noexcept override {
        if (!stream) return E_INVALIDARG;
        if (stream_ || !filePath_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        try {
            const std::wstring label = DetectModelStreamFormat(stream);
            if (!IsQiewerModelThumbnailExtension(label)) {
                return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            }
            stream_ = stream;
            stream_->AddRef();
            formatLabel_ = label;
            // Shell file streams often expose the original parsing path in
            // STATSTG. Prefer it when available so FBX relative texture paths
            // remain anchored beside the model instead of a temporary copy.
            STATSTG stat{};
            if (SUCCEEDED(stream->Stat(&stat, STATFLAG_DEFAULT)) && stat.pwcsName) {
                const std::wstring candidate(stat.pwcsName);
                CoTaskMemFree(stat.pwcsName);
                const DWORD attributes = GetFileAttributesW(candidate.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES &&
                    (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u &&
                    _wcsicmp(UppercaseExtensionLabel(candidate).c_str(), label.c_str()) == 0) {
                    filePath_ = candidate;
                }
            }
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR filePath, DWORD) noexcept override {
        if (!filePath || !*filePath) return E_INVALIDARG;
        if (stream_ || !filePath_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        try {
            filePath_ = filePath;
            formatLabel_ = UppercaseExtensionLabel(filePath_);
            return IsQiewerModelThumbnailExtension(formatLabel_) ? S_OK :
                HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT STDMETHODCALLTYPE GetThumbnail(UINT cx, HBITMAP* bitmap,
        WTS_ALPHATYPE* alphaType) noexcept override {
        if (!bitmap || !alphaType) return E_POINTER;
        *bitmap = nullptr;
        *alphaType = WTSAT_ARGB;
        if ((filePath_.empty() && !stream_) || cx == 0u) return E_INVALIDARG;
        try {
            // Valid models render their actual geometry in an isolated helper. The
            // old generic card remains only as a corrupt/timeout fallback, never as
            // the normal thumbnail representation.
            if (!filePath_.empty()) {
                *bitmap = CreateRenderedModelThumbnail(filePath_, cx, formatLabel_);
            } else if (stream_) {
                *bitmap = CreateRenderedModelThumbnailFromStream(stream_, cx, formatLabel_);
            }
            if (!*bitmap) *bitmap = CreateModelFormatThumbnail(cx, formatLabel_);
            return *bitmap ? S_OK : WINCODEC_ERR_UNSUPPORTEDOPERATION;
        } catch (...) {
            if (*bitmap) {
                DeleteObject(*bitmap);
                *bitmap = nullptr;
            }
            return E_UNEXPECTED;
        }
    }

private:
    ~QiewerModelThumbnailProvider() {
        SafeRelease(stream_);
        --gObjectCount;
    }
    std::atomic<ULONG> references_{1u};
    IStream* stream_ = nullptr;
    std::wstring filePath_;
    std::wstring formatLabel_;
};

class QiewerImageIconHandler final : public IPersistFile, public IExtractIconW {
public:
    QiewerImageIconHandler() noexcept { ++gObjectCount; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IExtractIconW) {
            *object = static_cast<IExtractIconW*>(this);
        } else if (iid == IID_IPersist || iid == IID_IPersistFile) {
            *object = static_cast<IPersistFile*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const ULONG references = --references_;
        if (references == 0u) delete this;
        return references;
    }

    HRESULT STDMETHODCALLTYPE GetClassID(CLSID* classId) noexcept override {
        if (!classId) return E_POINTER;
        *classId = kIconClsid;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsDirty() noexcept override { return S_FALSE; }

    HRESULT STDMETHODCALLTYPE Load(LPCOLESTR fileName, DWORD) noexcept override {
        if (!fileName || !*fileName) return E_INVALIDARG;
        try {
            filePath_ = fileName;
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT STDMETHODCALLTYPE Save(LPCOLESTR, BOOL) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SaveCompleted(LPCOLESTR) noexcept override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE GetCurFile(LPOLESTR* fileName) noexcept override {
        if (!fileName) return E_POINTER;
        *fileName = nullptr;
        const std::size_t bytes = (filePath_.size() + 1u) * sizeof(wchar_t);
        auto* result = static_cast<wchar_t*>(CoTaskMemAlloc(bytes));
        if (!result) return E_OUTOFMEMORY;
        std::memcpy(result, filePath_.c_str(), bytes);
        *fileName = result;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetIconLocation(UINT, PWSTR iconFile, UINT iconFileChars,
        int* iconIndex, UINT* flags) noexcept override {
        if (!iconFile || iconFileChars == 0u || !iconIndex || !flags) return E_POINTER;
        iconFile[0] = L'\0';
        std::wstring systemIconFile;
        int systemIconIndex = 0;
        const HRESULT hr = GetSystemImageFileIconLocation(systemIconFile, systemIconIndex);
        if (FAILED(hr)) return S_FALSE;
        if (systemIconFile.size() + 1u > static_cast<std::size_t>(iconFileChars)) return E_FAIL;
        std::memcpy(iconFile, systemIconFile.c_str(),
            (systemIconFile.size() + 1u) * sizeof(wchar_t));
        *iconIndex = systemIconIndex;
        // This is a real Windows system icon file/index pair. Let the Shell cache
        // the class icon and select the native 16/32/48/256 resource for each view.
        *flags = GIL_PERCLASS;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Extract(PCWSTR, UINT, HICON* largeIcon, HICON* smallIcon,
        UINT iconSize) noexcept override {
        if (largeIcon) *largeIcon = nullptr;
        if (smallIcon) *smallIcon = nullptr;
        std::wstring systemIconFile;
        int systemIconIndex = 0;
        const HRESULT hr = GetSystemImageFileIconLocation(systemIconFile, systemIconIndex);
        if (FAILED(hr)) return S_FALSE;
        // Delegate extraction back to Windows' default icon extractor. This avoids
        // ever scaling a Qiewer-owned or low-resolution bitmap into Jumbo view.
        return SHDefExtractIconW(systemIconFile.c_str(), systemIconIndex, 0u,
            largeIcon, smallIcon, iconSize);
    }

private:
    ~QiewerImageIconHandler() { --gObjectCount; }

    std::atomic<ULONG> references_{1};
    std::wstring filePath_;
};

using qiewer::shell_integration::ExtractShellSelection;
using qiewer::shell_integration::ShellSelectionLaunchMode;

HRESULT LaunchQiewerForShellSelection(const std::vector<std::wstring>& paths,
    ShellSelectionLaunchMode mode) noexcept {
    return qiewer::shell_integration::LaunchQiewerForShellSelection(
        qiewer::shell_integration::SiblingQiewerExecutable(reinterpret_cast<HMODULE>(&__ImageBase)),
        paths, mode);
}

// The static "Open with Qiewer" verb sends its whole Explorer selection here.
// A single selected path retains ordinary browsing semantics; only an actual
// multi-selection opts into the existing Compare startup contract.
HRESULT LaunchQiewerForShellSelection(const std::vector<std::wstring>& paths) noexcept {
    return LaunchQiewerForShellSelection(paths, ShellSelectionLaunchMode::Open);
}

HRESULT LaunchQiewerForQuickCompressionSelection(const std::vector<std::wstring>& paths) noexcept {
    return LaunchQiewerForShellSelection(paths, ShellSelectionLaunchMode::QuickCompression);
}

class QiewerOpenDropTarget final : public IDropTarget {
public:
    QiewerOpenDropTarget() noexcept { ++gObjectCount; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IDropTarget) *object = static_cast<IDropTarget*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const ULONG references = --references_;
        if (references == 0u) delete this;
        return references;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject*, DWORD, POINTL, DWORD* effect) noexcept override {
        if (effect) *effect = DROPEFFECT_COPY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* effect) noexcept override {
        if (effect) *effect = DROPEFFECT_COPY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* dataObject, DWORD, POINTL, DWORD* effect) noexcept override {
        if (effect) *effect = DROPEFFECT_NONE;
        // A null COM argument is not a user selection and must not launch UI.
        if (!dataObject) return E_INVALIDARG;
        std::vector<std::wstring> paths;
        HRESULT hr = ExtractShellSelection(dataObject, paths, 64u, true);
        if (hr == S_OK) hr = LaunchQiewerForShellSelection(paths);
        if (hr != S_OK) {
            if (FAILED(hr)) (void)qiewer::shell_integration::NotifyShellSelectionError(
                reinterpret_cast<HMODULE>(&__ImageBase), hr);
            return hr;
        }
        if (effect) *effect = DROPEFFECT_COPY;
        return S_OK;
    }
private:
    ~QiewerOpenDropTarget() { --gObjectCount; }
    std::atomic<ULONG> references_{1u};
};

class QiewerFormatConversionDropTarget final : public IDropTarget {
public:
    explicit QiewerFormatConversionDropTarget(
        ShellSelectionLaunchMode mode = ShellSelectionLaunchMode::QuickCompression) noexcept
        : mode_(mode) {
        ++gObjectCount;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IDropTarget) *object = static_cast<IDropTarget*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const ULONG references = --references_;
        if (references == 0u) delete this;
        return references;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject*, DWORD, POINTL, DWORD* effect) noexcept override {
        if (effect) *effect = DROPEFFECT_COPY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* effect) noexcept override {
        if (effect) *effect = DROPEFFECT_COPY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* dataObject, DWORD, POINTL, DWORD* effect) noexcept override {
        if (effect) *effect = DROPEFFECT_NONE;
        // A null COM argument is not a user selection and must not launch UI.
        if (!dataObject) return E_INVALIDARG;
        std::vector<std::wstring> paths;
        // A zero maximum means all paths in the CF_HDROP payload. This keeps
        // the batch panel's input identical to Explorer's complete selection.
        HRESULT hr = ExtractShellSelection(dataObject, paths, 0u, false);
        if (hr == S_OK) hr = LaunchQiewerForShellSelection(paths, mode_);
        if (hr != S_OK) {
            if (FAILED(hr)) (void)qiewer::shell_integration::NotifyShellSelectionError(
                reinterpret_cast<HMODULE>(&__ImageBase), hr);
            return hr;
        }
        if (effect) *effect = DROPEFFECT_COPY;
        return S_OK;
    }
private:
    ~QiewerFormatConversionDropTarget() { --gObjectCount; }
    std::atomic<ULONG> references_{1u};
    ShellSelectionLaunchMode mode_{ShellSelectionLaunchMode::QuickCompression};
};

enum class QiewerComClass {
    ThumbnailProvider,
    ModelThumbnailProvider,
    ImageIconHandler,
    CompareDropTarget,
    FormatConversionDropTarget,
    ExportImageDropTarget,
};

class QiewerThumbnailClassFactory final : public IClassFactory {
public:
    explicit QiewerThumbnailClassFactory(QiewerComClass comClass) noexcept
        : comClass_(comClass) {
        ++gObjectCount;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IClassFactory) *object = static_cast<IClassFactory*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const ULONG references = --references_;
        if (references == 0) delete this;
        return references;
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** object) noexcept override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        try {
            if (comClass_ == QiewerComClass::ModelThumbnailProvider) {
                auto* provider = new QiewerModelThumbnailProvider();
                const HRESULT result = provider->QueryInterface(iid, object);
                provider->Release();
                return result;
            }
            if (comClass_ == QiewerComClass::ImageIconHandler) {
                auto* handler = new QiewerImageIconHandler();
                const HRESULT result = handler->QueryInterface(iid, object);
                handler->Release();
                return result;
            }
            if (comClass_ == QiewerComClass::CompareDropTarget) {
                auto* target = new QiewerOpenDropTarget();
                const HRESULT result = target->QueryInterface(iid, object);
                target->Release();
                return result;
            }
            if (comClass_ == QiewerComClass::FormatConversionDropTarget) {
                auto* target = new QiewerFormatConversionDropTarget(
                    ShellSelectionLaunchMode::QuickCompression);
                const HRESULT result = target->QueryInterface(iid, object);
                target->Release();
                return result;
            }
            if (comClass_ == QiewerComClass::ExportImageDropTarget) {
                auto* target = new QiewerFormatConversionDropTarget(
                    ShellSelectionLaunchMode::ExportImage);
                const HRESULT result = target->QueryInterface(iid, object);
                target->Release();
                return result;
            }
            auto* provider = new QiewerThumbnailProvider();
            const HRESULT result = provider->QueryInterface(iid, object);
            provider->Release();
            return result;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) noexcept override {
        if (lock) {
            ++gServerLocks;
            return S_OK;
        }
        ULONG current = gServerLocks.load();
        for (;;) {
            if (current == 0u) return E_UNEXPECTED;
            if (gServerLocks.compare_exchange_weak(current, current - 1u)) break;
        }
        return S_OK;
    }

private:
    ~QiewerThumbnailClassFactory() { --gObjectCount; }
    std::atomic<ULONG> references_{1};
    QiewerComClass comClass_;
};

}  // namespace

extern "C" HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    try {
        QiewerComClass comClass = QiewerComClass::ThumbnailProvider;
        if (clsid == kClsid) {
            comClass = QiewerComClass::ThumbnailProvider;
        } else if (clsid == kModelThumbnailClsid) {
            comClass = QiewerComClass::ModelThumbnailProvider;
        } else if (clsid == kIconClsid) {
            comClass = QiewerComClass::ImageIconHandler;
        } else if (clsid == kCompareDropClsid) {
            comClass = QiewerComClass::CompareDropTarget;
        } else if (clsid == kFormatConversionDropClsid) {
            comClass = QiewerComClass::FormatConversionDropTarget;
        } else if (clsid == kExportImageDropClsid) {
            comClass = QiewerComClass::ExportImageDropTarget;
        } else {
            return CLASS_E_CLASSNOTAVAILABLE;
        }
        auto* factory = new QiewerThumbnailClassFactory(comClass);
        const HRESULT result = factory->QueryInterface(iid, object);
        factory->Release();
        return result;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}

extern "C" HRESULT STDAPICALLTYPE DllCanUnloadNow() {
    return gServerLocks.load() == 0 && gObjectCount.load() == 0 ? S_OK : S_FALSE;
}

extern "C" HRESULT STDAPICALLTYPE DllRegisterServer() {
    try {
        // Registration must return promptly. The installer/settings caller owns
        // cache invalidation after all registry changes have been committed.
        return RegisterClass();
    } catch (...) {
        return E_UNEXPECTED;
    }
}

extern "C" HRESULT STDAPICALLTYPE DllUnregisterServer() {
    try {
        return UnregisterClass();
    } catch (...) {
        return E_UNEXPECTED;
    }
}

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) noexcept {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
    return TRUE;
}
