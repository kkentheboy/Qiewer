#include "jpeg_fast_decoder.h"
#include "jpeg_preview_metadata.h"
#if defined(FASTICC_ENABLE_JPEG_TRACE)
#include "diagnostics.h"
#endif
#include "performance_metrics.h"
#include "raster_viewport_geometry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csetjmp>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#if defined(FASTICC_HAVE_LIBJPEG)
extern "C" {
#include <jpeglib.h>
}
#endif

namespace fasticc {
namespace {

#if defined(FASTICC_HAVE_LIBJPEG)
#if defined(_MSC_VER)
#pragma warning(push)
// std::jmp_buf is deliberately over-aligned on MSVC.  The resulting padding
// is required by the CRT and is not an ABI problem for this private helper.
#pragma warning(disable: 4324)
#endif
struct JpegErrorManager {
    jpeg_error_mgr base{};
    std::jmp_buf jump{};
    char message[JMSG_LENGTH_MAX]{};
    void* scratch1 = nullptr;
    void* scratch2 = nullptr;
    const std::function<bool()>* progressCancel = nullptr;
    bool allowProgressLongjmp = false;
    bool cancelledByProgress = false;
};

void JpegProgressMonitor(j_common_ptr common) {
    if (!common || !common->err) return;
    auto* manager = reinterpret_cast<JpegErrorManager*>(common->err);
    if (!manager->allowProgressLongjmp || !manager->progressCancel || !*manager->progressCancel) {
        return;
    }
    if ((*manager->progressCancel)()) {
        manager->cancelledByProgress = true;
        std::free(manager->scratch1);
        std::free(manager->scratch2);
        manager->scratch1 = nullptr;
        manager->scratch2 = nullptr;
        std::longjmp(manager->jump, 2);
    }
}
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

void JpegErrorExit(j_common_ptr common) {
    auto* manager = reinterpret_cast<JpegErrorManager*>(common->err);
    if (manager && common->err && common->err->format_message) {
        common->err->format_message(common, manager->message);
    }
    if (manager) {
        std::free(manager->scratch1);
        std::free(manager->scratch2);
        manager->scratch1 = nullptr;
        manager->scratch2 = nullptr;
    }
    std::longjmp(manager->jump, 1);
}

#if defined(_WIN32)
struct CreatedJpegFile {
    HANDLE creator = INVALID_HANDLE_VALUE;
    FILE* stream = nullptr;
};

bool MarkCreatedJpegFileForDeletion(HANDLE creator) noexcept {
    if (creator == INVALID_HANDLE_VALUE) return false;
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    return SetFileInformationByHandle(
        creator, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
}

void AbandonCreatedJpegFile(CreatedJpegFile& output) noexcept {
    if (output.stream) {
        std::fclose(output.stream);
        output.stream = nullptr;
    }
    if (output.creator != INVALID_HANDLE_VALUE) {
        MarkCreatedJpegFileForDeletion(output.creator);
        CloseHandle(output.creator);
        output.creator = INVALID_HANDLE_VALUE;
    }
}

bool CreateCreatedJpegFile(
    const std::wstring& path,
    CreatedJpegFile& output,
    DWORD* errorCode = nullptr) noexcept {
    if (errorCode) *errorCode = ERROR_SUCCESS;
    output.creator = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (output.creator == INVALID_HANDLE_VALUE) {
        if (errorCode) *errorCode = GetLastError();
        return false;
    }

    const FileIdentityRecord identity = QueryFileHandleIdentity(output.creator);
    if (!identity.valid || !identity.hasStableFileId) {
        AbandonCreatedJpegFile(output);
        if (errorCode) *errorCode = ERROR_INVALID_DATA;
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }

    HANDLE streamHandle = INVALID_HANDLE_VALUE;
    if (!DuplicateHandle(
            GetCurrentProcess(), output.creator,
            GetCurrentProcess(), &streamHandle,
            0u, FALSE, DUPLICATE_SAME_ACCESS)) {
        const DWORD lastError = GetLastError();
        AbandonCreatedJpegFile(output);
        if (errorCode) *errorCode = lastError ? lastError : ERROR_GEN_FAILURE;
        return false;
    }
    const int descriptor = _open_osfhandle(
        reinterpret_cast<intptr_t>(streamHandle), _O_BINARY | _O_RDWR);
    if (descriptor == -1) {
        const DWORD lastError = GetLastError();
        CloseHandle(streamHandle);
        AbandonCreatedJpegFile(output);
        if (errorCode) *errorCode = lastError ? lastError : ERROR_GEN_FAILURE;
        return false;
    }
    output.stream = _fdopen(descriptor, "wb");
    if (!output.stream) {
        const DWORD lastError = GetLastError();
        _close(descriptor);
        AbandonCreatedJpegFile(output);
        if (errorCode) *errorCode = lastError ? lastError : ERROR_GEN_FAILURE;
        return false;
    }
    return true;
}

std::wstring FormatCreatedJpegFileError(DWORD errorCode) {
    switch (errorCode) {
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
    case ERROR_SHARING_VIOLATION:
        return L"目标目录没有写入权限或受系统保护，无法创建 JPEG 临时文件";
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return L"目标磁盘空间不足，无法创建 JPEG 临时文件";
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_BAD_PATHNAME:
        return L"目标路径无效或目录不存在，无法创建 JPEG 临时文件";
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return L"无法以唯一创建方式建立 JPEG 临时文件（临时文件已存在）";
    default:
        if (errorCode != ERROR_SUCCESS) {
            return L"无法创建 JPEG 临时文件（Windows 错误 " + std::to_wstring(errorCode) + L"）";
        }
        return L"无法以唯一创建方式建立 JPEG 临时文件";
    }
}

bool CommitCreatedJpegFile(
    CreatedJpegFile& output,
    FileIdentityRecord* identity) noexcept {
    if (output.creator == INVALID_HANDLE_VALUE || !output.stream) return false;
    bool valid = std::fclose(output.stream) == 0;
    output.stream = nullptr;
    if (valid) valid = FlushFileBuffers(output.creator) != FALSE;
    FileIdentityRecord committed{};
    if (valid) {
        committed = QueryFileHandleIdentity(output.creator);
        valid = committed.valid && committed.hasStableFileId;
    }
    if (valid && identity) *identity = committed;
    if (!valid) {
        AbandonCreatedJpegFile(output);
        return false;
    }
    CloseHandle(output.creator);
    output.creator = INVALID_HANDLE_VALUE;
    return true;
}
#endif
using JpegTraceClock = std::chrono::steady_clock;

double JpegTraceMilliseconds(JpegTraceClock::time_point started) noexcept {
    return std::chrono::duration<double, std::milli>(
        JpegTraceClock::now() - started).count();
}

#if defined(FASTICC_ENABLE_JPEG_TRACE) && defined(_WIN32)
struct JpegTraceThreadCpuSample {
    std::uint64_t ticks100ns = 0u;
    bool valid = false;
};

JpegTraceThreadCpuSample JpegTraceSampleThreadCpu() noexcept {
    FILETIME creationTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (!GetThreadTimes(
            GetCurrentThread(), &creationTime, &exitTime, &kernelTime, &userTime)) {
        return {};
    }
    const auto toTicks = [](const FILETIME& time) noexcept {
        return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32u) |
            static_cast<std::uint64_t>(time.dwLowDateTime);
    };
    return {toTicks(kernelTime) + toTicks(userTime), true};
}

double JpegTraceThreadCpuMilliseconds(
    const JpegTraceThreadCpuSample& started,
    const JpegTraceThreadCpuSample& ended) noexcept {
    if (!started.valid || !ended.valid || ended.ticks100ns < started.ticks100ns) {
        return -1.0;
    }
    return static_cast<double>(ended.ticks100ns - started.ticks100ns) / 10000.0;
}
#endif

struct JpegDecodeTrace {
    UINT requestedTargetEdge = 0u;
    UINT effectiveTargetEdge = 0u;
    UINT fitViewportWidth = 0u;
    UINT fitViewportHeight = 0u;
    UINT sourceWidth = 0u;
    UINT sourceHeight = 0u;
    UINT decodedWidth = 0u;
    UINT decodedHeight = 0u;
    UINT outputWidth = 0u;
    UINT outputHeight = 0u;
    UINT orientation = 1u;
    unsigned int scaleNumerator = 8u;
    unsigned int scaleDenominator = 8u;
    bool progressive = false;
    bool progressiveStreaming = false;
    bool cmyk = false;
    bool draftCallback = false;
    bool draftSkipped = false;
    double headerMs = 0.0;
    double metadataMs = 0.0;
    double startDecompressMs = 0.0;
    double allocationMs = 0.0;
    double decodeBodyMs = 0.0;
    double bodyThreadCpuMs = -1.0;
    double finishMs = 0.0;
    double orientationMs = 0.0;
    double totalMs = 0.0;
    double totalThreadCpuMs = -1.0;
};

std::wstring JpegTraceFileName(const std::wstring& source) {
    if (source.empty()) return L"<unknown>";
    if (source.front() == L'<') return source;
    try {
        const std::wstring name = std::filesystem::path(source).filename().wstring();
        return name.empty() ? source : name;
    } catch (...) {
        return source;
    }
}

void EmitJpegDecodeTrace(
    const std::wstring& source,
    const wchar_t* inputKind,
    bool ok,
    bool cancelled,
    const JpegDecodeTrace& trace) noexcept {
#if defined(FASTICC_ENABLE_JPEG_TRACE)
    if (!VerboseDiagnosticsEnabled()) return;
    try {
        std::wstring message = L"file=" + JpegTraceFileName(source) +
            L" input=" + (inputKind ? inputKind : L"unknown") +
            L" ok=" + std::to_wstring(ok ? 1 : 0) +
            L" cancelled=" + std::to_wstring(cancelled ? 1 : 0) +
            L" requestedTargetEdge=" + std::to_wstring(trace.requestedTargetEdge) +
            L" effectiveTargetEdge=" + std::to_wstring(trace.effectiveTargetEdge) +
            L" viewport=" + std::to_wstring(trace.fitViewportWidth) + L"x" +
                std::to_wstring(trace.fitViewportHeight) +
            L" source=" + std::to_wstring(trace.sourceWidth) + L"x" + std::to_wstring(trace.sourceHeight) +
            L" scale=" + std::to_wstring(trace.scaleNumerator) + L"/" + std::to_wstring(trace.scaleDenominator) +
            L" decoded=" + std::to_wstring(trace.decodedWidth) + L"x" + std::to_wstring(trace.decodedHeight) +
            L" output=" + std::to_wstring(trace.outputWidth) + L"x" + std::to_wstring(trace.outputHeight) +
            L" orientation=" + std::to_wstring(trace.orientation) +
            L" progressive=" + std::to_wstring(trace.progressive ? 1 : 0) +
            L" streaming=" + std::to_wstring(trace.progressiveStreaming ? 1 : 0) +
            L" cmyk=" + std::to_wstring(trace.cmyk ? 1 : 0) +
            L" draftCallback=" + std::to_wstring(trace.draftCallback ? 1 : 0) +
            L" draftSkipped=" + std::to_wstring(trace.draftSkipped ? 1 : 0) +
            L" headerMs=" + std::to_wstring(trace.headerMs) +
            L" metadataMs=" + std::to_wstring(trace.metadataMs) +
            L" startMs=" + std::to_wstring(trace.startDecompressMs) +
            L" allocMs=" + std::to_wstring(trace.allocationMs) +
            L" bodyMs=" + std::to_wstring(trace.decodeBodyMs) +
            L" bodyThreadCpuMs=" + (trace.bodyThreadCpuMs >= 0.0
                ? std::to_wstring(trace.bodyThreadCpuMs) : L"n/a") +
            L" finishMs=" + std::to_wstring(trace.finishMs) +
            L" orientMs=" + std::to_wstring(trace.orientationMs) +
            L" totalMs=" + std::to_wstring(trace.totalMs) +
            L" totalThreadCpuMs=" + (trace.totalThreadCpuMs >= 0.0
                ? std::to_wstring(trace.totalThreadCpuMs) : L"n/a");
        AppendDiagnosticLogVerbose(L"JPEG_TRACE", message);
    } catch (...) {
    }
#else
    (void)source;
    (void)inputKind;
    (void)ok;
    (void)cancelled;
    (void)trace;
#endif
}

#endif

std::wstring WidenAscii(const char* text) {
    if (!text) return {};
    std::wstring result;
    while (*text) result.push_back(static_cast<unsigned char>(*text++));
    return result;
}

std::uint16_t Read16(const BYTE* p, bool little) {
    return little
        ? static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8u))
        : static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8u) | p[1]);
}

std::uint32_t Read32(const BYTE* p, bool little) {
    if (little) {
        return static_cast<std::uint32_t>(p[0]) |
            (static_cast<std::uint32_t>(p[1]) << 8u) |
            (static_cast<std::uint32_t>(p[2]) << 16u) |
            (static_cast<std::uint32_t>(p[3]) << 24u);
    }
    return (static_cast<std::uint32_t>(p[0]) << 24u) |
        (static_cast<std::uint32_t>(p[1]) << 16u) |
        (static_cast<std::uint32_t>(p[2]) << 8u) |
        static_cast<std::uint32_t>(p[3]);
}


const BYTE* ExifIfdAt(
    const BYTE* tiff,
    std::size_t tiffSize,
    bool little,
    std::uint32_t offset,
    std::uint16_t* countOut = nullptr) {
    if (!tiff || offset > tiffSize || tiffSize - offset < 2u) return nullptr;
    const BYTE* ifd = tiff + offset;
    const std::uint16_t count = Read16(ifd, little);
    const std::uint64_t required = 2ull + static_cast<std::uint64_t>(count) * 12ull;
    if (required > tiffSize - offset) return nullptr;
    if (countOut) *countOut = count;
    return ifd;
}

const BYTE* FindExifIfdEntry(
    const BYTE* tiff,
    std::size_t tiffSize,
    bool little,
    std::uint32_t ifdOffset,
    std::uint16_t tag) {
    std::uint16_t count = 0u;
    const BYTE* ifd = ExifIfdAt(tiff, tiffSize, little, ifdOffset, &count);
    if (!ifd) return nullptr;
    for (std::uint16_t i = 0u; i < count; ++i) {
        const BYTE* entry = ifd + 2u + static_cast<std::size_t>(i) * 12u;
        if (Read16(entry, little) == tag) return entry;
    }
    return nullptr;
}

bool ReadExifIfdU32Pointer(const BYTE* entry, bool little, std::uint32_t& value) {
    if (!entry) return false;
    const std::uint16_t type = Read16(entry + 2u, little);
    const std::uint32_t count = Read32(entry + 4u, little);
    if ((type != 4u && type != 13u) || count < 1u) return false;
    value = Read32(entry + 8u, little);
    return true;
}

bool ReadExifIfdShort(const BYTE* entry, bool little, std::uint16_t& value) {
    if (!entry || Read16(entry + 2u, little) != 3u || Read32(entry + 4u, little) < 1u) {
        return false;
    }
    value = Read16(entry + 8u, little);
    return true;
}

bool ExifAsciiStartsWith(
    const BYTE* tiff,
    std::size_t tiffSize,
    bool little,
    const BYTE* entry,
    const char prefix[4]) {
    if (!tiff || !entry || !prefix || Read16(entry + 2u, little) != 2u) return false;
    const std::uint32_t count = Read32(entry + 4u, little);
    if (count < 3u) return false;
    const BYTE* data = nullptr;
    if (count <= 4u) {
        data = entry + 8u;
    } else {
        const std::uint32_t offset = Read32(entry + 8u, little);
        if (offset > tiffSize || static_cast<std::uint64_t>(offset) + count > tiffSize) return false;
        data = tiff + offset;
    }
    return data[0] == static_cast<BYTE>(prefix[0]) &&
        data[1] == static_cast<BYTE>(prefix[1]) &&
        data[2] == static_cast<BYTE>(prefix[2]);
}

UINT ParseExifRgbColorSpace(const BYTE* data, std::size_t size) {
    if (!data || size < 14u || std::memcmp(data, "Exif\0\0", 6u) != 0) return 0u;
    const BYTE* tiff = data + 6u;
    const std::size_t tiffSize = size - 6u;
    if (tiffSize < 8u) return 0u;
    const bool little = tiff[0] == 'I' && tiff[1] == 'I';
    const bool big = tiff[0] == 'M' && tiff[1] == 'M';
    if ((!little && !big) || Read16(tiff + 2u, little) != 42u) return 0u;

    const std::uint32_t ifd0Offset = Read32(tiff + 4u, little);
    if (!ExifIfdAt(tiff, tiffSize, little, ifd0Offset)) return 0u;
    std::uint32_t exifIfdOffset = 0u;
    if (!ReadExifIfdU32Pointer(
            FindExifIfdEntry(tiff, tiffSize, little, ifd0Offset, 0x8769u),
            little, exifIfdOffset) ||
        !ExifIfdAt(tiff, tiffSize, little, exifIfdOffset)) {
        return 0u;
    }

    std::uint16_t colorSpace = 0u;
    ReadExifIfdShort(
        FindExifIfdEntry(tiff, tiffSize, little, exifIfdOffset, 0xA001u),
        little, colorSpace);

    std::uint32_t interoperabilityIfdOffset = 0u;
    const bool haveInteropIfd = ReadExifIfdU32Pointer(
        FindExifIfdEntry(tiff, tiffSize, little, exifIfdOffset, 0xA005u),
        little, interoperabilityIfdOffset) &&
        ExifIfdAt(tiff, tiffSize, little, interoperabilityIfdOffset);
    if (haveInteropIfd) {
        const BYTE* interoperabilityIndex = FindExifIfdEntry(
            tiff, tiffSize, little, interoperabilityIfdOffset, 0x0001u);
        // DCF optional color-space files use ColorSpace=Uncalibrated plus R03 to
        // identify Adobe RGB. R98 identifies the normal sRGB DCF color space.
        if (ExifAsciiStartsWith(tiff, tiffSize, little, interoperabilityIndex, "R03")) return 2u;
        if (ExifAsciiStartsWith(tiff, tiffSize, little, interoperabilityIndex, "R98")) return 1u;
    }

    // Windows Imaging Component also defines EXIF color-space value 2 as Adobe
    // RGB, so preserve it when a producer writes that direct hint.
    if (colorSpace == 2u) return 2u;
    if (colorSpace == 1u) return 1u;
    return 0u;
}

UINT ParseExifOrientation(const BYTE* data, std::size_t size) {
    if (!data || size < 14u || std::memcmp(data, "Exif\0\0", 6u) != 0) return 1u;
    const BYTE* tiff = data + 6u;
    const std::size_t tiffSize = size - 6u;
    if (tiffSize < 8u) return 1u;
    const bool little = tiff[0] == 'I' && tiff[1] == 'I';
    const bool big = tiff[0] == 'M' && tiff[1] == 'M';
    if ((!little && !big) || Read16(tiff + 2u, little) != 42u) return 1u;
    const std::uint32_t ifdOffset = Read32(tiff + 4u, little);
    if (ifdOffset > tiffSize - 2u) return 1u;
    const BYTE* ifd = tiff + ifdOffset;
    const std::uint16_t count = Read16(ifd, little);
    if (static_cast<std::size_t>(ifdOffset) + 2u + static_cast<std::size_t>(count) * 12u > tiffSize) return 1u;
    for (std::uint16_t i = 0; i < count; ++i) {
        const BYTE* entry = ifd + 2u + static_cast<std::size_t>(i) * 12u;
        if (Read16(entry, little) != 0x0112u) continue;
        if (Read16(entry + 2u, little) != 3u || Read32(entry + 4u, little) < 1u) return 1u;
        const UINT value = Read16(entry + 8u, little);
        return value >= 1u && value <= 8u ? value : 1u;
    }
    return 1u;
}

bool OrientPixels(
    const BYTE* source,
    UINT sourceWidth,
    UINT sourceHeight,
    UINT orientation,
    std::vector<BYTE>& output,
    UINT& outputWidth,
    UINT& outputHeight,
    const std::function<bool()>& shouldCancel) {
    if (shouldCancel && shouldCancel()) return false;
    const bool swapAxes = orientation >= 5u && orientation <= 8u;
    outputWidth = swapAxes ? sourceHeight : sourceWidth;
    outputHeight = swapAxes ? sourceWidth : sourceHeight;
    const std::size_t sourceBytes = static_cast<std::size_t>(sourceWidth) * sourceHeight * 4u;
    if (orientation == 1u) {
        output.assign(source, source + sourceBytes);
        return !(shouldCancel && shouldCancel());
    }
    output.assign(static_cast<std::size_t>(outputWidth) * outputHeight * 4u, 0u);
    std::atomic<bool> cancelled{false};
    const auto copyRows = [&](UINT firstRow, UINT lastRow) -> bool {
        for (UINT y = firstRow; y < lastRow; ++y) {
            if ((y & 7u) == 0u &&
                (cancelled.load(std::memory_order_relaxed) ||
                 (shouldCancel && shouldCancel()))) {
                cancelled.store(true, std::memory_order_relaxed);
                return false;
            }
            for (UINT x = 0; x < sourceWidth; ++x) {
                UINT dx = x, dy = y;
                switch (orientation) {
                    case 2: dx = sourceWidth - 1u - x; dy = y; break;
                    case 3: dx = sourceWidth - 1u - x; dy = sourceHeight - 1u - y; break;
                    case 4: dx = x; dy = sourceHeight - 1u - y; break;
                    case 5: dx = y; dy = x; break;
                    case 6: dx = sourceHeight - 1u - y; dy = x; break;
                    case 7: dx = sourceHeight - 1u - y; dy = sourceWidth - 1u - x; break;
                    case 8: dx = y; dy = sourceWidth - 1u - x; break;
                    default: break;
                }
                const BYTE* src = source +
                    (static_cast<std::size_t>(y) * sourceWidth + x) * 4u;
                BYTE* dst = output.data() +
                    (static_cast<std::size_t>(dy) * outputWidth + dx) * 4u;
                std::memcpy(dst, src, 4u);
            }
        }
        return true;
    };
    const unsigned int hardware = std::max(1u, std::thread::hardware_concurrency());
    const unsigned int usefulWorkers = std::max(1u, sourceHeight / 128u);
    const unsigned int workerCount = std::min({hardware, usefulWorkers, 8u});
    if (workerCount <= 1u) return copyRows(0u, sourceHeight);

    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    try {
        for (unsigned int worker = 0u; worker < workerCount; ++worker) {
            const UINT first = static_cast<UINT>((static_cast<std::uint64_t>(sourceHeight) * worker) / workerCount);
            const UINT last = static_cast<UINT>((static_cast<std::uint64_t>(sourceHeight) * (worker + 1u)) / workerCount);
            workers.emplace_back([&, first, last]() { copyRows(first, last); });
        }
        for (std::thread& worker : workers) worker.join();
        return !cancelled.load(std::memory_order_relaxed);
    } catch (...) {
        for (std::thread& worker : workers) if (worker.joinable()) worker.join();
        if (cancelled.load(std::memory_order_relaxed) || (shouldCancel && shouldCancel())) return false;
        return copyRows(0u, sourceHeight);
    }
}
#if defined(FASTICC_HAVE_LIBJPEG)
void ExtractSavedMarkers(
    jpeg_decompress_struct& info,
    UINT& orientation,
    UINT& exifRgbColorSpace,
    std::vector<BYTE>& iccProfile) {
    orientation = 1u;
    exifRgbColorSpace = 0u;
    std::array<std::vector<BYTE>, 255> iccChunks{};
    unsigned int chunkCount = 0u;
    for (jpeg_saved_marker_ptr marker = info.marker_list; marker; marker = marker->next) {
        if (marker->marker == JPEG_APP0 + 1 && marker->data_length >= 6u &&
            std::memcmp(marker->data, "Exif\0\0", 6u) == 0) {
            orientation = ParseExifOrientation(marker->data, marker->data_length);
            const UINT rgbHint = ParseExifRgbColorSpace(marker->data, marker->data_length);
            if (rgbHint != 0u) exifRgbColorSpace = rgbHint;
        }
        static constexpr char kIccSignature[] = "ICC_PROFILE";
        if (marker->marker == JPEG_APP0 + 2 && marker->data_length >= 14u &&
            std::memcmp(marker->data, kIccSignature, 11u) == 0 && marker->data[11] == 0) {
            const unsigned int sequence = marker->data[12];
            const unsigned int total = marker->data[13];
            if (sequence >= 1u && total >= 1u && sequence <= total && total < iccChunks.size()) {
                if (chunkCount == 0u || chunkCount == total) {
                    chunkCount = total;
                    iccChunks[sequence].assign(marker->data + 14u, marker->data + marker->data_length);
                }
            }
        }
    }
    if (chunkCount == 0u) return;
    std::size_t totalBytes = 0u;
    for (unsigned int i = 1u; i <= chunkCount; ++i) {
        if (iccChunks[i].empty()) { iccProfile.clear(); return; }
        if (totalBytes > 64u * 1024u * 1024u - iccChunks[i].size()) { iccProfile.clear(); return; }
        totalBytes += iccChunks[i].size();
    }
    iccProfile.reserve(totalBytes);
    for (unsigned int i = 1u; i <= chunkCount; ++i) {
        iccProfile.insert(iccProfile.end(), iccChunks[i].begin(), iccChunks[i].end());
    }
}

struct JpegScaleFraction {
    unsigned int numerator = 8u;
    unsigned int denominator = 8u;
};

constexpr JpegScaleFraction ChooseScaleFraction(UINT sourceEdge, UINT maximumEdge) {
    // Keep JPEG viewport decode on the fast reduced-IDCT ratios instead of
    // selecting arbitrary 1/8 steps such as 5/8, 6/8 or 7/8. A small
    // undershoot is intentional: when 1/4 or 1/2 reaches at least 90% of the
    // requested edge, accept the <=10% shortfall and let the final viewport
    // resampler make up the difference. This keeps a typical 6000px camera
    // JPEG on the 1/2 path for a ~3240px 4K-fit viewport, while a materially
    // larger target still falls back to full-resolution decode.
    if (maximumEdge == 0u || sourceEdge <= maximumEdge) return {};

    constexpr std::uint64_t kNearTargetPercent = 90u;
    const std::uint64_t nearTargetThreshold =
        static_cast<std::uint64_t>(maximumEdge) * kNearTargetPercent;

    const std::uint64_t oneEighth =
        (static_cast<std::uint64_t>(sourceEdge) + 7u) / 8u;
    if (oneEighth >= maximumEdge) return JpegScaleFraction{1u, 8u};

    const std::uint64_t oneQuarter =
        (static_cast<std::uint64_t>(sourceEdge) * 2u + 7u) / 8u;
    if (oneQuarter >= maximumEdge || oneQuarter * 100u >= nearTargetThreshold) {
        return JpegScaleFraction{2u, 8u};
    }

    const std::uint64_t oneHalf =
        (static_cast<std::uint64_t>(sourceEdge) * 4u + 7u) / 8u;
    if (oneHalf >= maximumEdge || oneHalf * 100u >= nearTargetThreshold) {
        return JpegScaleFraction{4u, 8u};
    }

    return {};
}

static_assert(ChooseScaleFraction(6000u, 3240u).numerator == 4u,
    "4K-fit camera JPEG should accept the near-target 1/2 decode");
static_assert(ChooseScaleFraction(6000u, 3840u).numerator == 8u,
    "materially undersized 1/2 decode must fall back to full resolution");
static_assert(ChooseScaleFraction(6000u, 1500u).numerator == 2u,
    "quarter-scale decode should remain available for smaller viewports");

bool DecodeOpenedJpeg(
    jpeg_decompress_struct& info,
    JpegErrorManager& errors,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    const ProgressivePreviewCallback& onProgressiveDraft,
    UINT fitViewportWidth,
    UINT fitViewportHeight,
    bool rejectPathologicalProgressiveCmyk,
    const std::function<bool()>& canSkipProgressiveDraft,
    JpegDecodeTrace* trace) {
    ScopedPerformanceStage timing(PerformanceStage::JpegDecode);
    if (trace) {
        trace->requestedTargetEdge = maximumEdge;
        trace->fitViewportWidth = fitViewportWidth;
        trace->fitViewportHeight = fitViewportHeight;
        trace->draftCallback = static_cast<bool>(onProgressiveDraft);
    }
    jpeg_save_markers(&info, JPEG_APP0 + 1, 0xFFFFu);
    jpeg_save_markers(&info, JPEG_APP0 + 2, 0xFFFFu);
    const auto headerStarted = JpegTraceClock::now();
    const int headerStatus = jpeg_read_header(&info, TRUE);
    if (trace) trace->headerMs = JpegTraceMilliseconds(headerStarted);
    if (headerStatus != JPEG_HEADER_OK) return false;

    UINT orientation = 1u;
    const auto metadataStarted = JpegTraceClock::now();
    ExtractSavedMarkers(info, orientation, output.exifRgbColorSpace, output.iccProfile);
    if (trace) trace->metadataMs = JpegTraceMilliseconds(metadataStarted);
    const UINT sourceFrameWidth = info.image_width;
    const UINT sourceFrameHeight = info.image_height;
    if (sourceFrameWidth == 0u || sourceFrameHeight == 0u) return false;
    const bool swapSourceAxes = orientation >= 5u && orientation <= 8u;
    output.sourceWidth = swapSourceAxes ? sourceFrameHeight : sourceFrameWidth;
    output.sourceHeight = swapSourceAxes ? sourceFrameWidth : sourceFrameHeight;
    output.orientation = orientation;
    if (trace) {
        trace->sourceWidth = output.sourceWidth;
        trace->sourceHeight = output.sourceHeight;
        trace->orientation = orientation;
    }

    // libjpeg-turbo deliberately does not perform CMYK -> RGB color management.
    // Preserve four channels and keep the legacy Adobe inversion normalization only
    // as a fallback representation. 4.5.81 no longer uses this codec-native CMYK
    // buffer as the primary Windows display/thumbnail source: the Windows WIC JPEG
    // decoder exposes GUID_WICPixelFormat32bppCMYK with defined conventional ink
    // semantics, removing the ambiguous Adobe APP14/YCCK interpretation from the
    // normal color-managed path.
    const bool sourceIsCmyk =
        info.jpeg_color_space == JCS_CMYK || info.jpeg_color_space == JCS_YCCK;
    // Adobe CMYK JPEGs use inverted component conventions. This applies to
    // both APP14 transform 0 (direct CMYK) and transform 2 (YCCK). libjpeg
    // converts YCCK to four CMYK-like output samples, but the Adobe storage
    // convention still requires normalizing all four channels before an ICC
    // transform or conventional CMYK fallback. The Photoshop CC 2019 YCCK
    // regression sample (APP14 transform 2, no ICC) is validated against this
    // invariant: the normalized first pixel is conventional CMYK, not the
    // purple-producing inverted sample tuple.
    const bool adobeInvertedCmyk =
        sourceIsCmyk && info.saw_Adobe_marker != FALSE &&
        (info.Adobe_transform == 0u || info.Adobe_transform == 2u);
    output.cmyk = sourceIsCmyk;
    if (trace) trace->cmyk = sourceIsCmyk;

    const UINT sourceEdge = std::max(output.sourceWidth, output.sourceHeight);
    UINT effectiveMaximumEdge = maximumEdge;
    constexpr std::uint64_t kUltraLargeForegroundPixels = 50000000ull;
    constexpr UINT kUltraLargeFirstPaintEdge = 1280u;
    const std::uint64_t sourcePixels =
        static_cast<std::uint64_t>(output.sourceWidth) * output.sourceHeight;
    // A >50 MP foreground progressive JPEG used to spend most of first-paint time
    // producing the old bounded "high quality" surface before the user could ask
    // for native pixels. The callback is present only for the visible foreground
    // lane, so cap that first-paint decode and let ViewerApp immediately schedule
    // the terminal source-resolution decode on its dedicated upgrade worker.
    if (onProgressiveDraft && effectiveMaximumEdge > kUltraLargeFirstPaintEdge &&
        sourcePixels > kUltraLargeForegroundPixels) {
        effectiveMaximumEdge = kUltraLargeFirstPaintEdge;
    }
    const UINT fitTargetEdge = FitViewportTargetEdge(
        output.sourceWidth, output.sourceHeight, fitViewportWidth, fitViewportHeight);
    if (fitTargetEdge != 0u && effectiveMaximumEdge != 0u) {
        effectiveMaximumEdge = std::min(effectiveMaximumEdge, fitTargetEdge);
    }
    const JpegScaleFraction scale = ChooseScaleFraction(sourceEdge, effectiveMaximumEdge);
    info.scale_num = scale.numerator;
    info.scale_denom = scale.denominator;
    if (trace) {
        trace->effectiveTargetEdge = effectiveMaximumEdge;
        trace->scaleNumerator = scale.numerator;
        trace->scaleDenominator = scale.denominator;
    }
    if (sourceIsCmyk) {
        info.out_color_space = JCS_CMYK;
    } else {
#if defined(JCS_EXTENSIONS)
        info.out_color_space = JCS_EXT_BGRA;
#else
        info.out_color_space = JCS_RGB;
#endif
    }
    info.do_fancy_upsampling = TRUE;
    info.do_block_smoothing = TRUE;

    const bool isProgressive = jpeg_has_multiple_scans(&info) != FALSE;
    if (trace) trace->progressive = isProgressive;
    if (rejectPathologicalProgressiveCmyk && isProgressive && sourceIsCmyk &&
        sourcePixels > 50000000ull) {
        output.rejectedPathologicalPrefetch = true;
        return false;
    }
    const bool useProgressiveStreaming = isProgressive && static_cast<bool>(onProgressiveDraft);
    const bool useProgressiveBufferedCancel =
        isProgressive && !useProgressiveStreaming && static_cast<bool>(shouldCancel);
    if (trace) trace->progressiveStreaming = useProgressiveStreaming;
    if (useProgressiveStreaming || useProgressiveBufferedCancel) {
        info.buffered_image = TRUE;
    }

    jpeg_progress_mgr progressMgr{};
    if (shouldCancel && (useProgressiveStreaming || useProgressiveBufferedCancel)) {
        progressMgr.progress_monitor = JpegProgressMonitor;
        errors.progressCancel = &shouldCancel;
        errors.cancelledByProgress = false;
        errors.allowProgressLongjmp = true;
        info.progress = &progressMgr;
    }

    const auto startDecompressStarted = JpegTraceClock::now();
    const boolean startOk = jpeg_start_decompress(&info);
    errors.allowProgressLongjmp = false;
    if (trace) trace->startDecompressMs = JpegTraceMilliseconds(startDecompressStarted);
    if (!startOk) {
        info.progress = nullptr;
        errors.progressCancel = nullptr;
        return false;
    }

    const UINT decodedWidth = info.output_width;
    const UINT decodedHeight = info.output_height;
    if (trace) {
        trace->decodedWidth = decodedWidth;
        trace->decodedHeight = decodedHeight;
    }
    if (decodedWidth == 0u || decodedHeight == 0u ||
        static_cast<std::uint64_t>(decodedWidth) * decodedHeight >
            static_cast<std::uint64_t>(SIZE_MAX / 4u)) {
        info.progress = nullptr;
        errors.progressCancel = nullptr;
        jpeg_abort_decompress(&info);
        return false;
    }
    const std::size_t unrotatedBytes =
        static_cast<std::size_t>(decodedWidth) * decodedHeight * 4u;
    const bool directOutput = orientation == 1u;
    BYTE* unrotated = nullptr;
    const auto allocateUnrotated = [&]() -> bool {
        if (unrotated) return true;
        const auto allocationStarted = JpegTraceClock::now();
        if (directOutput) {
            try {
                if (sourceIsCmyk) output.cmykPixels.resize(unrotatedBytes);
                else output.bgraPixels.resize(unrotatedBytes);
            } catch (...) {
                return false;
            }
            unrotated = sourceIsCmyk ? output.cmykPixels.data() : output.bgraPixels.data();
        } else {
            unrotated = static_cast<BYTE*>(std::malloc(unrotatedBytes));
            if (!unrotated) return false;
            // Every pixel is overwritten by jpeg_read_scanlines below; on error or
            // cancellation releaseUnrotated() discards the buffer before returning.
        }
        errors.scratch1 = directOutput ? nullptr : unrotated;
        if (trace) trace->allocationMs += JpegTraceMilliseconds(allocationStarted);
        return true;
    };
    const auto releaseUnrotated = [&]() {
        if (directOutput) {
            if (sourceIsCmyk) output.cmykPixels.clear();
            else output.bgraPixels.clear();
        } else {
            std::free(unrotated);
        }
        unrotated = nullptr;
        errors.scratch1 = nullptr;
    };

    const std::size_t fourChannelStride = static_cast<std::size_t>(decodedWidth) * 4u;
    constexpr UINT kJpegScanlineBatch = 16u;
    const auto decodeBodyStarted = JpegTraceClock::now();
#if defined(FASTICC_ENABLE_JPEG_TRACE) && defined(_WIN32)
    const auto decodeBodyThreadCpuStarted = trace
        ? JpegTraceSampleThreadCpu() : JpegTraceThreadCpuSample{};
#endif
    if (useProgressiveStreaming) {
        errors.allowProgressLongjmp = static_cast<bool>(shouldCancel);
        while (info.input_scan_number == 0 || !jpeg_input_complete(&info)) {
            if (shouldCancel && shouldCancel()) {
                errors.allowProgressLongjmp = false;
                info.progress = nullptr;
                errors.progressCancel = nullptr;
                output.cancelled = true;
                jpeg_abort_decompress(&info);
                releaseUnrotated();
                return false;
            }
            const int status = jpeg_consume_input(&info);
            if (status == JPEG_SCAN_COMPLETED || status == JPEG_REACHED_EOI || info.input_scan_number > 1) {
                break;
            }
        }
        errors.allowProgressLongjmp = false;

        // The foreground may already have painted a verified thumbnail while
        // this worker was consuming the first scan. Keep the buffered input
        // loop for cancellation even when its intermediate output is redundant.
        const bool skipDraft = !sourceIsCmyk && info.progressive_mode &&
            canSkipProgressiveDraft && canSkipProgressiveDraft();
        if (trace) trace->draftSkipped = skipDraft;
        if (!skipDraft && info.input_scan_number >= 1 && jpeg_start_output(&info, info.input_scan_number)) {
            std::vector<BYTE> draftBuffer;
            try { draftBuffer.resize(unrotatedBytes); } catch (...) { draftBuffer.clear(); }
            if (!draftBuffer.empty()) {
                bool draftFailed = false;
                if (sourceIsCmyk) {
                    JSAMPROW rows[kJpegScanlineBatch];
                    while (info.output_scanline < info.output_height) {
                        if (shouldCancel && shouldCancel()) {
                            info.progress = nullptr;
                            errors.progressCancel = nullptr;
                            output.cancelled = true;
                            jpeg_finish_output(&info);
                            jpeg_abort_decompress(&info);
                            releaseUnrotated();
                            return false;
                        }
                        const UINT startY = info.output_scanline;
                        const UINT wanted = std::min<UINT>(kJpegScanlineBatch, info.output_height - startY);
                        for (UINT i = 0u; i < wanted; ++i) {
                            rows[i] = draftBuffer.data() + static_cast<std::size_t>(startY + i) * fourChannelStride;
                        }
                        const JDIMENSION got = jpeg_read_scanlines(&info, rows, wanted);
                        if (got == 0u) {
                            draftFailed = true;
                            break;
                        }
                        if (adobeInvertedCmyk) {
                            for (JDIMENSION r = 0u; r < got; ++r) {
                                BYTE* row = rows[r];
                                for (std::size_t i = 0u; i < fourChannelStride; ++i) {
                                    row[i] = static_cast<BYTE>(255u - row[i]);
                                }
                            }
                        }
                    }
                } else {
#if defined(JCS_EXTENSIONS)
                    JSAMPROW rows[kJpegScanlineBatch];
                    while (info.output_scanline < info.output_height) {
                        if (shouldCancel && shouldCancel()) {
                            info.progress = nullptr;
                            errors.progressCancel = nullptr;
                            output.cancelled = true;
                            jpeg_finish_output(&info);
                            jpeg_abort_decompress(&info);
                            releaseUnrotated();
                            return false;
                        }
                        const UINT startY = info.output_scanline;
                        const UINT wanted = std::min<UINT>(kJpegScanlineBatch, info.output_height - startY);
                        for (UINT i = 0u; i < wanted; ++i) {
                            rows[i] = draftBuffer.data() + static_cast<std::size_t>(startY + i) * fourChannelStride;
                        }
                        if (jpeg_read_scanlines(&info, rows, wanted) == 0u) {
                            draftFailed = true;
                            break;
                        }
                    }
#else
                    BYTE* draftRgb = static_cast<BYTE*>(std::malloc(static_cast<std::size_t>(decodedWidth) * 3u));
                    if (draftRgb) {
                        while (info.output_scanline < info.output_height) {
                            if ((info.output_scanline & 15u) == 0u && shouldCancel && shouldCancel()) {
                                info.progress = nullptr;
                                errors.progressCancel = nullptr;
                                output.cancelled = true;
                                std::free(draftRgb);
                                jpeg_finish_output(&info);
                                jpeg_abort_decompress(&info);
                                releaseUnrotated();
                                return false;
                            }
                            JSAMPROW row = draftRgb;
                            const UINT y = info.output_scanline;
                            if (jpeg_read_scanlines(&info, &row, 1u) != 1u) {
                                draftFailed = true;
                                break;
                            }
                            BYTE* dst = draftBuffer.data() + static_cast<std::size_t>(y) * decodedWidth * 4u;
                            for (UINT x = 0u; x < decodedWidth; ++x) {
                                dst[x * 4u + 0u] = draftRgb[x * 3u + 2u];
                                dst[x * 4u + 1u] = draftRgb[x * 3u + 1u];
                                dst[x * 4u + 2u] = draftRgb[x * 3u + 0u];
                                dst[x * 4u + 3u] = 255u;
                            }
                        }
                        std::free(draftRgb);
                    } else {
                        draftFailed = true;
                    }
#endif
                }
                jpeg_finish_output(&info);

                if (!draftFailed && info.output_scanline == info.output_height &&
                    !(shouldCancel && shouldCancel())) {
                    FastJpegDecodeResult draftResult{};
                    draftResult.width = decodedWidth;
                    draftResult.height = decodedHeight;
                    draftResult.sourceWidth = output.sourceWidth;
                    draftResult.sourceHeight = output.sourceHeight;
                    draftResult.orientation = orientation;
                    draftResult.exifRgbColorSpace = output.exifRgbColorSpace;
                    draftResult.cmyk = sourceIsCmyk;
                    draftResult.iccProfile = output.iccProfile;
                    draftResult.usedLibjpeg = true;
                    draftResult.progressiveDraft = true;

                    if (directOutput) {
                        if (sourceIsCmyk) draftResult.cmykPixels = std::move(draftBuffer);
                        else draftResult.bgraPixels = std::move(draftBuffer);
                        onProgressiveDraft(std::move(draftResult));
                    } else {
                        bool draftOrientOk = false;
                        if (sourceIsCmyk) {
                            draftOrientOk = OrientPixels(draftBuffer.data(), decodedWidth, decodedHeight, orientation,
                                draftResult.cmykPixels, draftResult.width, draftResult.height, shouldCancel);
                        } else {
                            draftOrientOk = OrientPixels(draftBuffer.data(), decodedWidth, decodedHeight, orientation,
                                draftResult.bgraPixels, draftResult.width, draftResult.height, shouldCancel);
                        }
                        if (draftOrientOk && !(shouldCancel && shouldCancel())) {
                            onProgressiveDraft(std::move(draftResult));
                        }
                    }
                }
            }
        }

        errors.allowProgressLongjmp = static_cast<bool>(shouldCancel);
        while (!jpeg_input_complete(&info)) {
            if (shouldCancel && shouldCancel()) {
                errors.allowProgressLongjmp = false;
                info.progress = nullptr;
                errors.progressCancel = nullptr;
                output.cancelled = true;
                jpeg_abort_decompress(&info);
                releaseUnrotated();
                return false;
            }
            const int status = jpeg_consume_input(&info);
            if (status == JPEG_REACHED_EOI) break;
        }
        errors.allowProgressLongjmp = false;

        if (!jpeg_start_output(&info, info.input_scan_number)) {
            info.progress = nullptr;
            errors.progressCancel = nullptr;
            jpeg_abort_decompress(&info);
            releaseUnrotated();
            return false;
        }
    } else if (useProgressiveBufferedCancel) {
        // Even without a progressive draft callback (e.g. zoom-detail upgrade
        // worker), consume progressive scans in buffered mode so cancellation
        // is observed during scan decoding instead of blocking inside a single
        // monolithic jpeg_start_decompress() call.
        errors.allowProgressLongjmp = true;
        while (!jpeg_input_complete(&info)) {
            if (shouldCancel && shouldCancel()) {
                errors.allowProgressLongjmp = false;
                info.progress = nullptr;
                errors.progressCancel = nullptr;
                output.cancelled = true;
                jpeg_abort_decompress(&info);
                return false;
            }
            const int status = jpeg_consume_input(&info);
            if (status == JPEG_REACHED_EOI) break;
        }
        if (info.input_scan_number < 1 || !jpeg_start_output(&info, info.input_scan_number)) {
            errors.allowProgressLongjmp = false;
            info.progress = nullptr;
            errors.progressCancel = nullptr;
            jpeg_abort_decompress(&info);
            return false;
        }
        errors.allowProgressLongjmp = false;
    }

    info.progress = nullptr;
    errors.progressCancel = nullptr;

    // Defer final output pixel buffer allocation until progressive scan
    // consumption (and any draft output buffer) has completed, avoiding holding
    // unrotated + draftBuffer simultaneously or allocating on scan-stage cancel.
    if (!allocateUnrotated()) {
        jpeg_abort_decompress(&info);
        return false;
    }

    if (sourceIsCmyk) {
        JSAMPROW rows[kJpegScanlineBatch];
        while (info.output_scanline < info.output_height) {
            if (shouldCancel && shouldCancel()) {
                output.cancelled = true;
                jpeg_abort_decompress(&info);
                releaseUnrotated();
                return false;
            }
            const UINT startY = info.output_scanline;
            const UINT wanted = std::min<UINT>(kJpegScanlineBatch, info.output_height - startY);
            for (UINT i = 0u; i < wanted; ++i) {
                rows[i] = unrotated + static_cast<std::size_t>(startY + i) * fourChannelStride;
            }
            const JDIMENSION got = jpeg_read_scanlines(&info, rows, wanted);
            if (got == 0u) break;
            if (adobeInvertedCmyk) {
                for (JDIMENSION r = 0u; r < got; ++r) {
                    BYTE* row = rows[r];
                    for (std::size_t i = 0u; i < fourChannelStride; ++i) {
                        row[i] = static_cast<BYTE>(255u - row[i]);
                    }
                }
            }
        }
    } else {
#if defined(JCS_EXTENSIONS)
        JSAMPROW rows[kJpegScanlineBatch];
        while (info.output_scanline < info.output_height) {
            if (shouldCancel && shouldCancel()) {
                output.cancelled = true;
                jpeg_abort_decompress(&info);
                releaseUnrotated();
                return false;
            }
            const UINT startY = info.output_scanline;
            const UINT wanted = std::min<UINT>(kJpegScanlineBatch, info.output_height - startY);
            for (UINT i = 0u; i < wanted; ++i) {
                rows[i] = unrotated + static_cast<std::size_t>(startY + i) * fourChannelStride;
            }
            if (jpeg_read_scanlines(&info, rows, wanted) == 0u) break;
        }
#else
        BYTE* rgb = static_cast<BYTE*>(std::malloc(static_cast<std::size_t>(decodedWidth) * 3u));
        if (!rgb) {
            jpeg_abort_decompress(&info);
            releaseUnrotated();
            return false;
        }
        errors.scratch2 = rgb;
        while (info.output_scanline < info.output_height) {
            if ((info.output_scanline & 15u) == 0u && shouldCancel && shouldCancel()) {
                output.cancelled = true;
                jpeg_abort_decompress(&info);
                std::free(rgb);
                releaseUnrotated();
                errors.scratch2 = nullptr;
                return false;
            }
            JSAMPROW row = rgb;
            const UINT y = info.output_scanline;
            if (jpeg_read_scanlines(&info, &row, 1u) != 1u) break;
            BYTE* dst = unrotated + static_cast<std::size_t>(y) * decodedWidth * 4u;
            for (UINT x = 0; x < decodedWidth; ++x) {
                dst[x * 4u + 0u] = rgb[x * 3u + 2u];
                dst[x * 4u + 1u] = rgb[x * 3u + 1u];
                dst[x * 4u + 2u] = rgb[x * 3u + 0u];
                dst[x * 4u + 3u] = 255u;
            }
        }
        std::free(rgb);
        errors.scratch2 = nullptr;
#endif
    }

#if defined(FASTICC_ENABLE_JPEG_TRACE) && defined(_WIN32)
    if (trace) {
        trace->bodyThreadCpuMs = JpegTraceThreadCpuMilliseconds(
            decodeBodyThreadCpuStarted, JpegTraceSampleThreadCpu());
    }
#endif
    if (trace) trace->decodeBodyMs = JpegTraceMilliseconds(decodeBodyStarted);
    if (info.output_scanline != info.output_height) {
        if (useProgressiveStreaming || useProgressiveBufferedCancel) jpeg_finish_output(&info);
        jpeg_abort_decompress(&info);
        releaseUnrotated();
        return false;
    }
    const auto finishStarted = JpegTraceClock::now();
    if (useProgressiveStreaming || useProgressiveBufferedCancel) {
        jpeg_finish_output(&info);
    }
    jpeg_finish_decompress(&info);
    if (trace) trace->finishMs = JpegTraceMilliseconds(finishStarted);
    if (directOutput) {
        output.width = decodedWidth;
        output.height = decodedHeight;
        if (trace) {
            trace->outputWidth = output.width;
            trace->outputHeight = output.height;
        }
        errors.scratch1 = nullptr;
        output.usedLibjpeg = sourceIsCmyk
            ? !output.cmykPixels.empty() : !output.bgraPixels.empty();
        return output.usedLibjpeg;
    }

    const auto orientationStarted = JpegTraceClock::now();
    ScopedPerformanceStage orientationTiming(PerformanceStage::Orientation);
    bool orientationComplete = false;
    try {
        if (sourceIsCmyk) {
            orientationComplete = OrientPixels(unrotated, decodedWidth, decodedHeight, orientation,
                output.cmykPixels, output.width, output.height, shouldCancel);
        } else {
            orientationComplete = OrientPixels(unrotated, decodedWidth, decodedHeight, orientation,
                output.bgraPixels, output.width, output.height, shouldCancel);
        }
    } catch (...) {
        releaseUnrotated();
        throw;
    }
    if (!orientationComplete) {
        output.cancelled = true;
        output.bgraPixels.clear();
        output.cmykPixels.clear();
        releaseUnrotated();
        return false;
    }
    if (trace) {
        trace->orientationMs = JpegTraceMilliseconds(orientationStarted);
        trace->outputWidth = output.width;
        trace->outputHeight = output.height;
    }
    std::free(unrotated);
    errors.scratch1 = nullptr;
    output.usedLibjpeg = sourceIsCmyk
        ? !output.cmykPixels.empty() : !output.bgraPixels.empty();
    return output.usedLibjpeg;
}
#endif

#if defined(FASTICC_HAVE_LIBJPEG)
struct JpegMarkerCopy {
    int marker = 0;
    std::vector<unsigned char> bytes;
};

bool ReadMetadataPrefix(const std::wstring& path, std::vector<unsigned char>& bytes) {
    ScopedPerformanceStage timing(PerformanceStage::DiskRead);
    bytes.clear();
    if (path.empty()) return false;
#ifdef _WIN32
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0) file = nullptr;
#else
    FILE* file = std::fopen(std::filesystem::path(path).string().c_str(), "rb");
#endif
    if (!file) return false;
    constexpr std::size_t kChunkBytes = 64u * 1024u;
    constexpr std::size_t kMaximumPrefix = 16u * 1024u * 1024u;
    bool eof = false;
    const auto ensureAvailable = [&](std::size_t needed) -> bool {
        if (needed > kMaximumPrefix) needed = kMaximumPrefix;
        while (bytes.size() < needed && !eof && bytes.size() < kMaximumPrefix) {
            const std::size_t oldSize = bytes.size();
            const std::size_t toRead = std::min<std::size_t>(kChunkBytes, kMaximumPrefix - oldSize);
            try {
                bytes.resize(oldSize + toRead);
            } catch (...) {
                bytes.clear();
                eof = true;
                return false;
            }
            const std::size_t got = std::fread(bytes.data() + oldSize, 1u, toRead, file);
            bytes.resize(oldSize + got);
            if (got < toRead) eof = true;
        }
        return bytes.size() >= needed;
    };

    if (!ensureAvailable(4u) || bytes[0] != 0xffu || bytes[1] != 0xd8u) {
        std::fclose(file);
        bytes.clear();
        return false;
    }

    // Stream JPEG headers in 64 KiB chunks and stop immediately at SOS (0xDA) or
    // EOI (0xD9) instead of eagerly reading up to 16 MiB of compressed entropy data.
    std::size_t pos = 2u;
    while (pos < kMaximumPrefix) {
        if (!ensureAvailable(pos + 2u)) break;
        if (bytes[pos] != 0xffu) {
            ++pos;
            continue;
        }
        while (pos < kMaximumPrefix) {
            if (!ensureAvailable(pos + 1u)) break;
            if (bytes[pos] != 0xffu) break;
            ++pos;
        }
        if (pos >= bytes.size()) break;
        const unsigned char marker = bytes[pos++];
        if (marker == 0xdau || marker == 0xd9u) {
            bytes.resize(pos);
            break;
        }
        if (marker == 0x01u || (marker >= 0xd0u && marker <= 0xd7u)) continue;
        if (!ensureAvailable(pos + 2u)) break;
        const std::size_t length =
            (static_cast<std::size_t>(bytes[pos]) << 8u) | bytes[pos + 1u];
        pos += 2u;
        if (length < 2u || length - 2u > kMaximumPrefix - pos) break;
        pos += length - 2u;
        if (!ensureAvailable(pos)) break;
    }
    std::fclose(file);
    return bytes.size() >= 4u;
}

void Write16(unsigned char* p, std::uint16_t value, bool little) noexcept {
    if (little) { p[0] = static_cast<unsigned char>(value & 0xffu); p[1] = static_cast<unsigned char>(value >> 8u); }
    else { p[0] = static_cast<unsigned char>(value >> 8u); p[1] = static_cast<unsigned char>(value & 0xffu); }
}

void Write32(unsigned char* p, std::uint32_t value, bool little) noexcept {
    for (unsigned int i = 0; i < 4u; ++i)
        p[little ? i : 3u - i] = static_cast<unsigned char>(value >> (i * 8u));
}

struct JpegOutputDensity {
    unsigned int x = 1u;
    unsigned int y = 1u;
    bool physical = false;
};

// Reuse the existing bounds-checked TIFF readers. Do not move any TIFF data:
// MakerNote and shooting metadata may contain offsets relative to this header.
struct ExifOutputView {
    unsigned char* tiff = nullptr;
    std::size_t size = 0;
    bool little = false;
    std::uint32_t ifd0 = 0;
    unsigned char* nextIfd = nullptr;

    explicit ExifOutputView(std::vector<unsigned char>& payload) : ExifOutputView(payload.data(),payload.size(),false) {}
    ExifOutputView(unsigned char* data,std::size_t length,bool allowRawTiff) {
        if (length>=6u && std::memcmp(data,"Exif\0\0",6u)==0) {data+=6u;length-=6u;}
        else if (!allowRawTiff) return;
        if (length<8u) return;
        little = data[0] == 'I' && data[1] == 'I';
        if ((!little && !(data[0] == 'M' && data[1] == 'M')) ||
            Read16(data + 2u, little) != 42u) return;
        ifd0 = Read32(data + 4u, little);
        std::uint16_t count = 0u;
        if (ifd0 < 8u || !ExifIfdAt(data, length, little, ifd0, &count)) return;
        const auto next = static_cast<std::size_t>(ifd0) + 2u + static_cast<std::size_t>(count) * 12u;
        if (length - next < 4u) return;
        tiff = data;
        size = length;
        nextIfd = tiff + next;
    }

    unsigned char* Entry(std::uint32_t ifd, std::uint16_t tag) const {
        if (!tiff || ifd < 8u) return nullptr;
        return const_cast<unsigned char*>(FindExifIfdEntry(tiff, size, little, ifd, tag));
    }

    unsigned char* Rational(std::uint16_t tag) const {
        const auto* entry = Entry(ifd0, tag);
        if (!entry || Read16(entry + 2u, little) != 5u || Read32(entry + 4u, little) != 1u)
            return nullptr;
        const auto offset = Read32(entry + 8u, little);
        if (offset < 8u || offset > size || size - offset < 8u) return nullptr;
        return tiff + offset;
    }

    void SetScalar(std::uint32_t ifd, std::uint16_t tag, std::uint32_t value) const {
        auto* entry = Entry(ifd, tag);
        if (!entry || Read32(entry + 4u, little) != 1u) return;
        const auto type = Read16(entry + 2u, little);
        if (type == 4u || (type == 3u && value > 65535u)) {
            Write16(entry + 2u, 4u, little);
            Write32(entry + 8u, value, little);
        } else if (type == 3u) {
            Write16(entry + 8u, static_cast<std::uint16_t>(value), little);
            Write16(entry + 10u, 0u, little);
        }
    }

    JpegOutputDensity Density() const {
        std::uint16_t unit = 0u;
        const auto* x = Rational(0x011au);
        const auto* y = Rational(0x011bu);
        if (!x || !y || !ReadExifIfdShort(Entry(ifd0, 0x0128u), little, unit) ||
            (unit != 2u && unit != 3u)) return {};
        const auto dpi = [&](const unsigned char* p) {
            const auto den = Read32(p + 4u, little);
            if (!den) return 0u;
            const double value = static_cast<double>(Read32(p, little)) / den *
                (unit == 3u ? 2.54 : 1.0);
            if (value < 0.5 || value >= 65535.5) return 0u;
            return static_cast<unsigned int>(value + 0.5);
        };
        const auto dx = dpi(x), dy = dpi(y);
        return dx && dy ? JpegOutputDensity{dx, dy, true} : JpegOutputDensity{};
    }

    bool RemoveThumbnail() const {
        if (!tiff) return false;
        const auto ifd1 = Read32(nextIfd, little);
        if (!ifd1) return true;
        std::uint16_t count = 0u;
        if (ifd1 < 8u || ifd1 <= static_cast<std::size_t>(nextIfd - tiff) ||
            !ExifIfdAt(tiff, size, little, ifd1, &count)) return false;
        const auto end = static_cast<std::size_t>(ifd1) + 2u + static_cast<std::size_t>(count) * 12u;
        if (size - end < 4u || Read32(tiff + end, little) != 0u) return false;
        // EXIF IFD1 can also contain uncompressed strips. If this is not a
        // normal JPEG thumbnail, drop the APP1 rather than retain source pixels.
        if (Entry(ifd1, 0x0111u) || Entry(ifd1, 0x0144u)) return false;
        std::uint32_t offset = 0u, length = 0u;
        if (!ReadExifIfdU32Pointer(Entry(ifd1, 0x0201u), little, offset) ||
            !ReadExifIfdU32Pointer(Entry(ifd1, 0x0202u), little, length) ||
            offset < end + 4u || offset > size || length < 2u ||
            length > size - offset || tiff[offset] != 0xffu || tiff[offset + 1u] != 0xd8u) return false;
        // Unlink IFD1 AND wipe the old preview bytes, so scanning the APP1
        // payload cannot recover the original JPEG after a redaction or crop.
        std::fill(tiff + offset, tiff + offset + length, static_cast<unsigned char>(0));
        std::fill(tiff + ifd1, tiff + end + 4u, static_cast<unsigned char>(0));
        Write32(nextIfd, 0u, little);
        return true;
    }

    bool Normalize(std::uint32_t width, std::uint32_t height,
                   const JpegOutputDensity& density) const {
        if (!RemoveThumbnail()) return false;
        SetScalar(ifd0, 0x0112u, 1u);
        SetScalar(ifd0, 0x0100u, width);
        SetScalar(ifd0, 0x0101u, height);
        std::uint32_t exifIfd = 0u;
        if (ReadExifIfdU32Pointer(Entry(ifd0, 0x8769u), little, exifIfd)) {
            SetScalar(exifIfd, 0xa001u, 1u);
            SetScalar(exifIfd, 0xa002u, width);
            SetScalar(exifIfd, 0xa003u, height);
        }
        // Only update valid existing rationals. For an incomplete/invalid
        // resolution tuple, the EXIF unit must not assert a physical density.
        auto* x = Rational(0x011au);
        auto* y = Rational(0x011bu);
        if (x && y) {
            Write32(x, density.x, little); Write32(x + 4u, 1u, little);
            Write32(y, density.y, little); Write32(y + 4u, 1u, little);
            SetScalar(ifd0, 0x0128u, density.physical ? 2u : 1u);
        } else {
            SetScalar(ifd0, 0x0128u, 1u);
        }
        return true;
    }
};

std::vector<JpegMarkerCopy> CollectMetadataMarkers(const std::wstring& sourcePath,
    std::uint32_t width, std::uint32_t height, unsigned int requestedDpi,
    JpegOutputDensity& density) {
    if (requestedDpi) {
        const auto dpi = std::clamp(requestedDpi, 1u, 65535u);
        density = {dpi, dpi, true};
    }
    JpegOutputDensity jfifDensity{};
    std::vector<JpegMarkerCopy> result;
    std::vector<unsigned char> bytes;
    if (!ReadMetadataPrefix(sourcePath, bytes) || bytes[0] != 0xffu || bytes[1] != 0xd8u) return result;
    std::size_t pos = 2u;
    while (pos + 4u <= bytes.size()) {
        if (bytes[pos] != 0xffu) { ++pos; continue; }
        while (pos < bytes.size() && bytes[pos] == 0xffu) ++pos;
        if (pos >= bytes.size()) break;
        const unsigned char marker = bytes[pos++];
        if (marker == 0xdau || marker == 0xd9u) break;
        if (marker == 0x01u || (marker >= 0xd0u && marker <= 0xd7u)) continue;
        if (pos + 2u > bytes.size()) break;
        const std::size_t length = (static_cast<std::size_t>(bytes[pos]) << 8u) | bytes[pos + 1u];
        pos += 2u;
        if (length < 2u || pos + length - 2u > bytes.size()) break;
        if (!requestedDpi && marker == 0xe0u && length >= 16u &&
            std::memcmp(bytes.data() + pos, "JFIF\0", 5u) == 0) {
            const auto unit = bytes[pos + 7u];
            const auto x = Read16(bytes.data() + pos + 8u, false);
            const auto y = Read16(bytes.data() + pos + 10u, false);
            if ((unit == 1u || unit == 2u) && x && y) {
                const auto dx = static_cast<unsigned int>(x * (unit == 2u ? 2.54 : 1.0) + 0.5);
                const auto dy = static_cast<unsigned int>(y * (unit == 2u ? 2.54 : 1.0) + 0.5);
                if (dx <= 65535u && dy <= 65535u) jfifDensity = {dx, dy, true};
            }
        }
        const bool preserve = marker == 0xe1u || marker == 0xedu || marker == 0xfeu;
        if (preserve && length - 2u <= 65533u) {
            JpegMarkerCopy copy;
            copy.marker = marker;
            copy.bytes.assign(bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                bytes.begin() + static_cast<std::ptrdiff_t>(pos + length - 2u));
            result.push_back(std::move(copy));
        }
        pos += length - 2u;
    }
    const auto isExif = [](const JpegMarkerCopy& marker) {
        return marker.marker == 0xe1u && marker.bytes.size() >= 6u &&
            std::memcmp(marker.bytes.data(), "Exif\0\0", 6u) == 0;
    };
    if (!requestedDpi) {
        for (auto& marker : result) {
            if (!isExif(marker)) continue;
            const auto candidate = ExifOutputView(marker.bytes).Density();
            if (candidate.physical) { density = candidate; break; }
        }
        if (!density.physical) density = jfifDensity;
    }
    std::vector<JpegXmpMarker> xmp;
    std::vector<std::size_t> xmpIndices;
    std::vector<bool> keep(result.size(),true),isXmp(result.size(),false);
    for (std::size_t i=0;i<result.size();++i) {
        auto& marker=result[i];
        if(IsJpegXmpMarker(marker.marker,marker.bytes.data(),marker.bytes.size())) {
            xmp.push_back({marker.bytes.data(),marker.bytes.size()});xmpIndices.push_back(i);isXmp[i]=true;
        }
    }
    SanitizeJpegXmpGroup(xmp,width,height);
    for(std::size_t i=0;i<xmp.size();++i) keep[xmpIndices[i]]=!xmp[i].discard;
    const auto nestedExif=[&](unsigned char* data,std::size_t size) {
        return ExifOutputView(data,size,true).Normalize(width,height,density);
    };
    std::size_t write=0;
    for(std::size_t i=0;i<result.size();++i) {
        auto& marker=result[i];
        if(!isXmp[i]) keep[i]=!DiscardOrSanitizeJpegPreviewMarker(marker.marker,marker.bytes.data(),marker.bytes.size(),width,height,false,nestedExif) &&
            (!isExif(marker) || ExifOutputView(marker.bytes).Normalize(width,height,density));
        if(keep[i]) {if(write!=i)result[write]=std::move(marker);++write;}
    }
    result.resize(write);
    return result;
}
#endif

}  // namespace

bool FastJpegDecoderAvailable() noexcept {
#if defined(FASTICC_HAVE_LIBJPEG)
    return true;
#else
    return false;
#endif
}

bool ProbeJpegDecodeTraits(const std::wstring& path, JpegDecodeTraits& traits) noexcept {
    traits = JpegDecodeTraits{};
#if !defined(FASTICC_HAVE_LIBJPEG)
    (void)path;
    return false;
#else
    if (path.empty()) return false;
#ifdef _WIN32
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0) file = nullptr;
#else
    FILE* file = std::fopen(std::filesystem::path(path).string().c_str(), "rb");
#endif
    if (!file) return false;

    jpeg_decompress_struct info{};
    JpegErrorManager errors{};
    info.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = JpegErrorExit;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4611)
#endif
    if (setjmp(errors.jump)) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        jpeg_destroy_decompress(&info);
        std::fclose(file);
        traits = JpegDecodeTraits{};
        return false;
    }
    jpeg_create_decompress(&info);
    jpeg_stdio_src(&info, file);
    const int headerStatus = jpeg_read_header(&info, TRUE);
    if (headerStatus == JPEG_HEADER_OK) {
        traits.width = info.image_width;
        traits.height = info.image_height;
        traits.progressive = jpeg_has_multiple_scans(&info) != FALSE;
        traits.cmyk = info.jpeg_color_space == JCS_CMYK || info.jpeg_color_space == JCS_YCCK;
    }
    jpeg_destroy_decompress(&info);
    std::fclose(file);
    return headerStatus == JPEG_HEADER_OK && traits.width != 0u && traits.height != 0u;
#endif
}

bool DecodeJpegFast(
    const std::wstring& path,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage) {
    return DecodeJpegFast(path, maximumEdge, shouldCancel, output, errorMessage, {});
}

bool DecodeJpegFast(
    const std::wstring& path,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft) {
    return DecodeJpegFast(path, maximumEdge, shouldCancel, output, errorMessage,
        onProgressiveDraft, 0u, 0u);
}

bool DecodeJpegFast(
    const std::wstring& path,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft,
    UINT fitViewportWidth,
    UINT fitViewportHeight,
    bool rejectPathologicalProgressiveCmyk,
    const std::function<bool()>& canSkipProgressiveDraft) {
    output = FastJpegDecodeResult{};
#if !defined(FASTICC_HAVE_LIBJPEG)
    (void)path; (void)maximumEdge; (void)shouldCancel; (void)onProgressiveDraft;
    (void)fitViewportWidth; (void)fitViewportHeight; (void)rejectPathologicalProgressiveCmyk;
    (void)canSkipProgressiveDraft;
    if (errorMessage) *errorMessage = L"libjpeg-turbo/libjpeg 未启用";
    return false;
#else
    if (path.empty()) return false;
#ifdef _WIN32
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0) file = nullptr;
#else
    FILE* file = std::fopen(std::filesystem::path(path).string().c_str(), "rb");
#endif
    if (!file) {
        if (errorMessage) *errorMessage = L"无法打开 JPEG";
        return false;
    }

    jpeg_decompress_struct info{};
    JpegErrorManager errors{};
    info.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = JpegErrorExit;
#if defined(_MSC_VER)
#pragma warning(push)
// libjpeg's documented error model requires setjmp/longjmp.  All resources
// that can be live across a libjpeg call are POD/CRT allocations tracked by
// JpegErrorManager, so no C++ destructor is bypassed by this jump target.
#pragma warning(disable: 4611)
#endif
    if (setjmp(errors.jump)) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        const bool wasCancelled = errors.cancelledByProgress;
        jpeg_destroy_decompress(&info);
        std::fclose(file);
        output = FastJpegDecodeResult{};
        output.cancelled = wasCancelled;
        if (!wasCancelled && errorMessage) *errorMessage = WidenAscii(errors.message);
        return false;
    }
    jpeg_create_decompress(&info);
    jpeg_stdio_src(&info, file);
    JpegDecodeTrace trace{};
    const auto traceTotalStarted = JpegTraceClock::now();
#if defined(FASTICC_ENABLE_JPEG_TRACE) && defined(_WIN32)
    const auto traceTotalThreadCpuStarted = JpegTraceSampleThreadCpu();
#endif
    const bool ok = DecodeOpenedJpeg(info, errors, maximumEdge, shouldCancel, output,
        onProgressiveDraft, fitViewportWidth, fitViewportHeight,
        rejectPathologicalProgressiveCmyk, canSkipProgressiveDraft, &trace);
#if defined(FASTICC_ENABLE_JPEG_TRACE) && defined(_WIN32)
    trace.totalThreadCpuMs = JpegTraceThreadCpuMilliseconds(
        traceTotalThreadCpuStarted, JpegTraceSampleThreadCpu());
#endif
    trace.totalMs = JpegTraceMilliseconds(traceTotalStarted);
    jpeg_destroy_decompress(&info);
    std::fclose(file);
    EmitJpegDecodeTrace(path, L"stdio", ok, output.cancelled, trace);
    return ok;
#endif
}

bool DecodeJpegFastMemory(
    const std::vector<BYTE>& encodedJpeg,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage) {
    return DecodeJpegFastMemory(encodedJpeg, maximumEdge, shouldCancel, output, errorMessage, {});
}

bool DecodeJpegFastMemory(
    const std::vector<BYTE>& encodedJpeg,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft) {
    return DecodeJpegFastMemory(
        encodedJpeg, maximumEdge, shouldCancel, output, errorMessage,
        onProgressiveDraft, 0u, 0u);
}

bool DecodeJpegFastMemory(
    const std::vector<BYTE>& encodedJpeg,
    UINT maximumEdge,
    const std::function<bool()>& shouldCancel,
    FastJpegDecodeResult& output,
    std::wstring* errorMessage,
    const ProgressivePreviewCallback& onProgressiveDraft,
    UINT fitViewportWidth,
    UINT fitViewportHeight) {
    output = FastJpegDecodeResult{};
#if !defined(FASTICC_HAVE_LIBJPEG)
    (void)encodedJpeg; (void)maximumEdge; (void)shouldCancel; (void)onProgressiveDraft;
    (void)fitViewportWidth; (void)fitViewportHeight;
    if (errorMessage) *errorMessage = L"libjpeg-turbo/libjpeg 未启用";
    return false;
#else
    if (encodedJpeg.size() < 4u || encodedJpeg.size() > std::numeric_limits<unsigned long>::max()) {
        return false;
    }
    jpeg_decompress_struct info{};
    JpegErrorManager errors{};
    info.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = JpegErrorExit;
#if defined(_MSC_VER)
#pragma warning(push)
// libjpeg's documented error model requires setjmp/longjmp.  All resources
// that can be live across a libjpeg call are POD/CRT allocations tracked by
// JpegErrorManager, so no C++ destructor is bypassed by this jump target.
#pragma warning(disable: 4611)
#endif
    if (setjmp(errors.jump)) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        const bool wasCancelled = errors.cancelledByProgress;
        jpeg_destroy_decompress(&info);
        output = FastJpegDecodeResult{};
        output.cancelled = wasCancelled;
        if (!wasCancelled && errorMessage) *errorMessage = WidenAscii(errors.message);
        return false;
    }
    jpeg_create_decompress(&info);
    jpeg_mem_src(&info, const_cast<unsigned char*>(encodedJpeg.data()),
        static_cast<unsigned long>(encodedJpeg.size()));
    JpegDecodeTrace trace{};
    const auto traceTotalStarted = JpegTraceClock::now();
#if defined(FASTICC_ENABLE_JPEG_TRACE) && defined(_WIN32)
    const auto traceTotalThreadCpuStarted = JpegTraceSampleThreadCpu();
#endif
    const bool ok = DecodeOpenedJpeg(info, errors, maximumEdge, shouldCancel, output,
        onProgressiveDraft, fitViewportWidth, fitViewportHeight, false, {}, &trace);
#if defined(FASTICC_ENABLE_JPEG_TRACE) && defined(_WIN32)
    trace.totalThreadCpuMs = JpegTraceThreadCpuMilliseconds(
        traceTotalThreadCpuStarted, JpegTraceSampleThreadCpu());
#endif
    trace.totalMs = JpegTraceMilliseconds(traceTotalStarted);
    jpeg_destroy_decompress(&info);
    EmitJpegDecodeTrace(L"<memory>", L"memory", ok, output.cancelled, trace);
    return ok;
#endif
}

bool EncodeJpegFast(
    const std::wstring& path,
    const DecodedImage& image,
    const FastJpegEncodeOptions& options,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage,
    FileIdentityRecord* outIdentity) {
    if (outIdentity) *outIdentity = {};
#if !defined(FASTICC_HAVE_LIBJPEG)
    (void)path; (void)image; (void)options; (void)shouldCancel;
    (void)outIdentity;
    if (errorMessage) *errorMessage = L"libjpeg-turbo/libjpeg 未启用";
    return false;
#else
    if (path.empty() || image.width == 0u || image.height == 0u ||
        image.srgbPixels.size() < static_cast<std::size_t>(image.width) * image.height * 4u) {
        if (errorMessage) *errorMessage = L"JPEG 编码输入无效";
        return false;
    }
#ifdef _WIN32
    CreatedJpegFile output{};
    DWORD createError = ERROR_SUCCESS;
    if (!CreateCreatedJpegFile(path, output, &createError)) {
        if (errorMessage) *errorMessage = FormatCreatedJpegFileError(createError);
        return false;
    }
    FILE* file = output.stream;
#else
    FILE* file = std::fopen(std::filesystem::path(path).string().c_str(), "wb");
#endif
    if (!file) {
#ifdef _WIN32
        AbandonCreatedJpegFile(output);
#else
        if (file) {
            std::fclose(file);
            std::remove(std::filesystem::path(path).string().c_str());
        }
#endif
        if (errorMessage) *errorMessage = L"无法创建 JPEG 临时文件";
        return false;
    }
    JpegOutputDensity density{};
    const std::vector<JpegMarkerCopy> markers = CollectMetadataMarkers(
        options.metadataSource, image.width, image.height, options.densityDpi, density);
    jpeg_compress_struct info{};
    JpegErrorManager errors{};
    info.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = JpegErrorExit;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4611)
#endif
    if (setjmp(errors.jump)) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        jpeg_destroy_compress(&info);
#ifdef _WIN32
        AbandonCreatedJpegFile(output);
#else
        std::fclose(file);
        std::remove(std::filesystem::path(path).string().c_str());
#endif
        if (errorMessage) *errorMessage = WidenAscii(errors.message);
        return false;
    }
    jpeg_create_compress(&info);
    jpeg_stdio_dest(&info, file);
    info.image_width = image.width;
    info.image_height = image.height;
#if defined(JCS_EXTENSIONS)
    info.input_components = 4;
    info.in_color_space = JCS_EXT_BGRX;
#else
    info.input_components = 3;
    info.in_color_space = JCS_RGB;
#endif
    jpeg_set_defaults(&info);
    info.density_unit = density.physical ? 1 : 0;
    info.X_density = static_cast<UINT16>(density.x);
    info.Y_density = static_cast<UINT16>(density.y);
    jpeg_set_quality(&info, std::clamp(options.quality, 1, 100), TRUE);
    info.optimize_coding = options.optimizeHuffman ? TRUE : FALSE;
    if (options.progressive) jpeg_simple_progression(&info);
    if (options.chroma444 && info.num_components >= 3) {
        info.comp_info[0].h_samp_factor = 1; info.comp_info[0].v_samp_factor = 1;
        info.comp_info[1].h_samp_factor = 1; info.comp_info[1].v_samp_factor = 1;
        info.comp_info[2].h_samp_factor = 1; info.comp_info[2].v_samp_factor = 1;
    }
    jpeg_start_compress(&info, TRUE);
    for (const auto& marker : markers) {
        if (!marker.bytes.empty()) jpeg_write_marker(&info, marker.marker,
            marker.bytes.data(), static_cast<unsigned int>(marker.bytes.size()));
    }
#if !defined(JCS_EXTENSIONS)
    const std::size_t rgbRowBytes = static_cast<std::size_t>(image.width) * 3u;
    errors.scratch1 = std::malloc(rgbRowBytes);
    if (!errors.scratch1) {
        jpeg_destroy_compress(&info);
#ifdef _WIN32
        AbandonCreatedJpegFile(output);
#else
        std::fclose(file);
        std::remove(std::filesystem::path(path).string().c_str());
#endif
        if (errorMessage) *errorMessage = L"内存分配失败";
        return false;
    }
    unsigned char* rgbRow = static_cast<unsigned char*>(errors.scratch1);
#endif
#if defined(JCS_EXTENSIONS)
    constexpr UINT kEncodeScanlineBatch = 16u;
    const std::size_t bgraRowStride = static_cast<std::size_t>(image.width) * 4u;
    JSAMPROW rows[kEncodeScanlineBatch];
    while (info.next_scanline < info.image_height) {
        if (shouldCancel && shouldCancel()) {
            std::free(errors.scratch1);
            errors.scratch1 = nullptr;
            jpeg_abort_compress(&info);
            jpeg_destroy_compress(&info);
#ifdef _WIN32
            AbandonCreatedJpegFile(output);
#else
            std::fclose(file);
            std::remove(std::filesystem::path(path).string().c_str());
#endif
            if (errorMessage) *errorMessage = L"操作已取消";
            return false;
        }
        const UINT startY = info.next_scanline;
        const UINT wanted = std::min<UINT>(kEncodeScanlineBatch, info.image_height - startY);
        for (UINT i = 0u; i < wanted; ++i) {
            rows[i] = const_cast<JSAMPROW>(
                image.srgbPixels.data() + static_cast<std::size_t>(startY + i) * bgraRowStride);
        }
        jpeg_write_scanlines(&info, rows, wanted);
    }
#else
    while (info.next_scanline < info.image_height) {
        if (shouldCancel && shouldCancel()) {
            std::free(errors.scratch1);
            errors.scratch1 = nullptr;
            jpeg_abort_compress(&info);
            jpeg_destroy_compress(&info);
#ifdef _WIN32
            AbandonCreatedJpegFile(output);
#else
            std::fclose(file);
            std::remove(std::filesystem::path(path).string().c_str());
#endif
            if (errorMessage) *errorMessage = L"操作已取消";
            return false;
        }
        const unsigned char* source = image.srgbPixels.data() +
            static_cast<std::size_t>(info.next_scanline) * image.width * 4u;
        for (UINT x = 0u; x < image.width; ++x) {
            rgbRow[static_cast<std::size_t>(x) * 3u + 0u] = source[static_cast<std::size_t>(x) * 4u + 2u];
            rgbRow[static_cast<std::size_t>(x) * 3u + 1u] = source[static_cast<std::size_t>(x) * 4u + 1u];
            rgbRow[static_cast<std::size_t>(x) * 3u + 2u] = source[static_cast<std::size_t>(x) * 4u + 0u];
        }
        JSAMPROW row = rgbRow;
        jpeg_write_scanlines(&info, &row, 1u);
    }
#endif
    std::free(errors.scratch1);
    errors.scratch1 = nullptr;
    jpeg_finish_compress(&info);
    jpeg_destroy_compress(&info);
#ifdef _WIN32
    if (!CommitCreatedJpegFile(output, outIdentity)) {
        if (errorMessage) *errorMessage = L"JPEG 输出对象身份或刷新状态无法确认";
        return false;
    }
#else
    std::fclose(file);
#endif
    return true;
#endif
}

bool EncodeJpegFastMemory(
    const DecodedImage& image,
    const FastJpegEncodeOptions& options,
    std::vector<BYTE>& encodedOut,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage) {
    encodedOut.clear();
#if !defined(FASTICC_HAVE_LIBJPEG)
    (void)image; (void)options; (void)shouldCancel;
    if (errorMessage) *errorMessage = L"libjpeg-turbo/libjpeg 未启用";
    return false;
#else
    if (image.width == 0u || image.height == 0u ||
        image.srgbPixels.size() < static_cast<std::size_t>(image.width) * image.height * 4u) {
        if (errorMessage) *errorMessage = L"JPEG 编码输入无效";
        return false;
    }
    JpegOutputDensity density{};
    const std::vector<JpegMarkerCopy> markers = CollectMetadataMarkers(
        options.metadataSource, image.width, image.height, options.densityDpi, density);
    jpeg_compress_struct info{};
    JpegErrorManager errors{};
    info.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = JpegErrorExit;
    unsigned char* memBuffer = nullptr;
    unsigned long memSize = 0u;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4611)
#endif
    if (setjmp(errors.jump)) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        jpeg_destroy_compress(&info);
        if (memBuffer) std::free(memBuffer);
        encodedOut.clear();
        if (errorMessage) *errorMessage = WidenAscii(errors.message);
        return false;
    }
    jpeg_create_compress(&info);
    jpeg_mem_dest(&info, &memBuffer, &memSize);
    info.image_width = image.width;
    info.image_height = image.height;
#if defined(JCS_EXTENSIONS)
    info.input_components = 4;
    info.in_color_space = JCS_EXT_BGRX;
#else
    info.input_components = 3;
    info.in_color_space = JCS_RGB;
#endif
    jpeg_set_defaults(&info);
    info.density_unit = density.physical ? 1 : 0;
    info.X_density = static_cast<UINT16>(density.x);
    info.Y_density = static_cast<UINT16>(density.y);
    jpeg_set_quality(&info, std::clamp(options.quality, 1, 100), TRUE);
    info.optimize_coding = options.optimizeHuffman ? TRUE : FALSE;
    if (options.progressive) jpeg_simple_progression(&info);
    if (options.chroma444 && info.num_components >= 3) {
        info.comp_info[0].h_samp_factor = 1; info.comp_info[0].v_samp_factor = 1;
        info.comp_info[1].h_samp_factor = 1; info.comp_info[1].v_samp_factor = 1;
        info.comp_info[2].h_samp_factor = 1; info.comp_info[2].v_samp_factor = 1;
    }
    jpeg_start_compress(&info, TRUE);
    for (const auto& marker : markers) {
        if (!marker.bytes.empty()) {
            jpeg_write_marker(&info, marker.marker,
                marker.bytes.data(), static_cast<unsigned int>(marker.bytes.size()));
        }
    }
#if !defined(JCS_EXTENSIONS)
    const std::size_t rgbRowBytes = static_cast<std::size_t>(image.width) * 3u;
    errors.scratch1 = std::malloc(rgbRowBytes);
    if (!errors.scratch1) {
        jpeg_destroy_compress(&info);
        if (memBuffer) std::free(memBuffer);
        if (errorMessage) *errorMessage = L"内存分配失败";
        return false;
    }
    unsigned char* rgbRow = static_cast<unsigned char*>(errors.scratch1);
#endif
#if defined(JCS_EXTENSIONS)
    constexpr UINT kEncodeScanlineBatch = 16u;
    const std::size_t bgraRowStride = static_cast<std::size_t>(image.width) * 4u;
    JSAMPROW rows[kEncodeScanlineBatch];
    while (info.next_scanline < info.image_height) {
        if (shouldCancel && shouldCancel()) {
            std::free(errors.scratch1);
            errors.scratch1 = nullptr;
            jpeg_abort_compress(&info);
            jpeg_destroy_compress(&info);
            if (memBuffer) std::free(memBuffer);
            if (errorMessage) *errorMessage = L"操作已取消";
            return false;
        }
        const UINT startY = info.next_scanline;
        const UINT wanted = std::min<UINT>(kEncodeScanlineBatch, info.image_height - startY);
        for (UINT i = 0u; i < wanted; ++i) {
            rows[i] = const_cast<JSAMPROW>(
                image.srgbPixels.data() + static_cast<std::size_t>(startY + i) * bgraRowStride);
        }
        jpeg_write_scanlines(&info, rows, wanted);
    }
#else
    while (info.next_scanline < info.image_height) {
        if (shouldCancel && shouldCancel()) {
            std::free(errors.scratch1);
            errors.scratch1 = nullptr;
            jpeg_abort_compress(&info);
            jpeg_destroy_compress(&info);
            if (memBuffer) std::free(memBuffer);
            if (errorMessage) *errorMessage = L"操作已取消";
            return false;
        }
        const unsigned char* source = image.srgbPixels.data() +
            static_cast<std::size_t>(info.next_scanline) * image.width * 4u;
        for (UINT x = 0u; x < image.width; ++x) {
            rgbRow[static_cast<std::size_t>(x) * 3u + 0u] = source[static_cast<std::size_t>(x) * 4u + 2u];
            rgbRow[static_cast<std::size_t>(x) * 3u + 1u] = source[static_cast<std::size_t>(x) * 4u + 1u];
            rgbRow[static_cast<std::size_t>(x) * 3u + 2u] = source[static_cast<std::size_t>(x) * 4u + 0u];
        }
        JSAMPROW row = rgbRow;
        jpeg_write_scanlines(&info, &row, 1u);
    }
#endif
    std::free(errors.scratch1);
    errors.scratch1 = nullptr;
    jpeg_finish_compress(&info);
    jpeg_destroy_compress(&info);
    if (!memBuffer || memSize == 0u) {
        if (memBuffer) std::free(memBuffer);
        if (errorMessage) *errorMessage = L"JPEG 内存编码输出为空";
        return false;
    }
    try {
        encodedOut.assign(memBuffer, memBuffer + memSize);
    } catch (...) {
        std::free(memBuffer);
        encodedOut.clear();
        if (errorMessage) *errorMessage = L"内存分配失败";
        return false;
    }
    std::free(memBuffer);
    return true;
#endif
}

bool WriteJpegBytesToCreatedFile(
    const std::wstring& path,
    const std::vector<BYTE>& encodedBytes,
    FileIdentityRecord* outIdentity,
    std::wstring* errorMessage) {
    if (outIdentity) *outIdentity = {};
    if (path.empty() || encodedBytes.empty()) {
        if (errorMessage) *errorMessage = L"JPEG 写入参数无效";
        return false;
    }
#ifdef _WIN32
    CreatedJpegFile output{};
    DWORD createError = ERROR_SUCCESS;
    if (!CreateCreatedJpegFile(path, output, &createError)) {
        if (errorMessage) *errorMessage = FormatCreatedJpegFileError(createError);
        return false;
    }
    const std::size_t written = std::fwrite(
        encodedBytes.data(), 1u, encodedBytes.size(), output.stream);
    if (written != encodedBytes.size()) {
        AbandonCreatedJpegFile(output);
        if (errorMessage) *errorMessage = L"写入 JPEG 临时文件失败";
        return false;
    }
    if (!CommitCreatedJpegFile(output, outIdentity)) {
        if (errorMessage) *errorMessage = L"JPEG 输出对象身份或刷新状态无法确认";
        return false;
    }
    return true;
#else
    FILE* file = std::fopen(std::filesystem::path(path).string().c_str(), "wb");
    if (!file) {
        if (errorMessage) *errorMessage = L"无法创建 JPEG 临时文件";
        return false;
    }
    const std::size_t written = std::fwrite(encodedBytes.data(), 1u, encodedBytes.size(), file);
    std::fclose(file);
    if (written != encodedBytes.size()) {
        std::remove(std::filesystem::path(path).string().c_str());
        if (errorMessage) *errorMessage = L"写入 JPEG 临时文件失败";
        return false;
    }
    return true;
#endif
}

}  // namespace fasticc
