#include "raw_worker.h"
#include "atomic_file_writer.h"
#include "diagnostics.h"
#ifndef QIEWER_MEDIA_WORKER_SERVER
#include "ipc/media_worker_client_win.h"
#endif
#include "performance_metrics.h"
#include "raw_core/raw_core_libraw_adapter.h"
#include "raw_orientation.h"
#include "raw_white_balance.h"
#include "shooting_metadata.h"
#pragma warning(push)
// The shipped LibRaw SDK exposes C++ stream helper classes marked dllexport.
// Qiewer dynamically loads its C ABI and only needs libraw_data_t here for
// the version-guarded documented half_size parameter.
#pragma warning(disable : 4251)
#include <libraw/libraw.h>
#pragma warning(pop)
#include <wincodec.h>
#include <shobjidl_core.h>
#include <shlwapi.h>
#include <propvarutil.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")

namespace fasticc {
namespace {

constexpr std::size_t kMaximumPreviewBytes = 128u * 1024u * 1024u;
constexpr std::size_t kMaximumFullRawBytes = 768u * 1024u * 1024u;
constexpr std::size_t kMaximumShootingMetadataBytes = 4096u;
constexpr std::size_t kFastHeadBytes = 48u * 1024u * 1024u;
constexpr std::size_t kFastTailBytes = 16u * 1024u * 1024u;

bool RawPreviewCancelled(const std::function<bool()>& shouldCancel) noexcept {
    try { return shouldCancel && shouldCancel(); }
    catch (...) { return true; }
}

std::wstring QuoteArgument(const std::wstring& value) {
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'\"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(L'\"');
            backslashes = 0;
            continue;
        }
        quoted.append(backslashes, L'\\');
        backslashes = 0;
        quoted.push_back(ch);
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'\"');
    return quoted;
}

std::wstring ExecutablePath() {
    std::vector<wchar_t> buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return std::wstring(buffer.data(), length);
}

std::wstring LocalAppDataFolder() {
    std::vector<wchar_t> buffer(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(
        L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return std::wstring(buffer.data(), length);
}

std::uint64_t Fnv1a64(const void* data, std::size_t size, std::uint64_t seed = 1469598103934665603ull) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    std::uint64_t hash = seed;
    for (std::size_t index = 0; index < size; ++index) {
        hash ^= bytes[index];
        hash *= 1099511628211ull;
    }
    return hash;
}

UINT NormalizeRawPreviewEdge(UINT edge) noexcept {
    edge = std::clamp<UINT>(edge == 0u ? 2048u : edge, 512u, 4096u);
    if (edge <= 1280u) return 1280u;
    if (edge <= 2048u) return 2048u;
    if (edge <= 2560u) return 2560u;
    return 4096u;
}

std::wstring PersistentPreviewPath(const std::wstring& source, UINT edge, bool allowShell) {
    edge = NormalizeRawPreviewEdge(edge);
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &attributes)) {
        return {};
    }
    const std::wstring localAppData = LocalAppDataFolder();
    if (localAppData.empty()) return {};

    std::uint64_t hash = Fnv1a64(source.data(), source.size() * sizeof(wchar_t));
    hash = Fnv1a64(&attributes.nFileSizeHigh, sizeof(attributes.nFileSizeHigh), hash);
    hash = Fnv1a64(&attributes.nFileSizeLow, sizeof(attributes.nFileSizeLow), hash);
    hash = Fnv1a64(&attributes.ftLastWriteTime, sizeof(attributes.ftLastWriteTime), hash);
    hash = Fnv1a64(&edge, sizeof(edge), hash);
    // v8 removes shell-badged RAW previews from the main-canvas cache contract.
    // Keep the parameter for protocol compatibility, but it no longer partitions
    // cache entries because shell pixels are never accepted.
    (void)allowShell;
    constexpr std::uint32_t kCacheVersion = 8;
    hash = Fnv1a64(&kCacheVersion, sizeof(kCacheVersion), hash);

    wchar_t hashText[32]{};
    swprintf_s(hashText, L"%016llx", static_cast<unsigned long long>(hash));
    const std::filesystem::path folder =
        std::filesystem::path(localAppData) / L"Qiewer" / L"RawCache";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) return {};
    const std::filesystem::path target = folder / (std::wstring(hashText) + L".preview");
    // Preserve useful cache work across the FastICCView -> Qiewer rename. Move
    // individual cache entries lazily instead of copying a potentially huge RAW
    // cache during application startup.
    if (!std::filesystem::exists(target, error)) {
        error.clear();
        const std::filesystem::path legacy = std::filesystem::path(localAppData) /
            L"FastICCView" / L"RawCache" / target.filename();
        if (std::filesystem::exists(legacy, error)) {
            error.clear();
            std::filesystem::rename(legacy, target, error);
            if (error) {
                error.clear();
                std::filesystem::copy_file(legacy, target,
                    std::filesystem::copy_options::skip_existing, error);
            }
        }
        error.clear();
    }
    return target.wstring();
}

std::wstring PersistentFailurePath(const std::wstring& previewPath) {
    if (previewPath.empty()) return {};
    std::filesystem::path path(previewPath);
    path.replace_extension(L".fail");
    return path.wstring();
}

std::wstring PreviewMetadataPath(const std::wstring& previewPath) {
    return previewPath.empty() ? std::wstring{} : previewPath + L".meta";
}

struct RawPreviewMetaHeader {
    std::uint32_t magic = 0x51524D31u;
    std::uint32_t version = 1u;
    std::uint32_t previewSource = 0u;
    std::uint32_t containerOrientation = 0u;
    std::uint64_t payloadSize = 0u;
    std::uint64_t payloadFnv1a = 0u;
};
static_assert(sizeof(RawPreviewMetaHeader) == 32u);

void TrimPersistentRawCache(std::uintmax_t maximumBytes = 1024ull * 1024ull * 1024ull) {
    const std::wstring localAppData = LocalAppDataFolder();
    if (localAppData.empty()) return;
    const std::filesystem::path folder =
        std::filesystem::path(localAppData) / L"Qiewer" / L"RawCache";
    std::error_code error;
    if (!std::filesystem::exists(folder, error)) return;

    struct Entry {
        std::filesystem::path path;
        std::uintmax_t size = 0;
        std::filesystem::file_time_type modified{};
    };
    std::vector<Entry> entries;
    std::uintmax_t total = 0;
    for (const auto& item : std::filesystem::directory_iterator(folder, error)) {
        if (error) break;
        if (!item.is_regular_file(error)) continue;
        Entry entry;
        entry.path = item.path();
        entry.size = item.file_size(error);
        if (error) { error.clear(); continue; }
        entry.modified = item.last_write_time(error);
        if (error) { error.clear(); continue; }
        total += entry.size;
        entries.push_back(std::move(entry));
    }
    if (total <= maximumBytes) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& left, const Entry& right) {
        return left.modified < right.modified;
    });
    for (const Entry& entry : entries) {
        if (total <= maximumBytes * 9ull / 10ull) break;
        std::filesystem::remove(entry.path, error);
        if (!error) total = total > entry.size ? total - entry.size : 0;
        error.clear();
        if (entry.path.extension() != L".meta") {
            std::filesystem::remove(PreviewMetadataPath(entry.path.wstring()), error);
            error.clear();
        }
    }
}

std::wstring TemporaryPreviewPath() {
    std::vector<wchar_t> temp(MAX_PATH + 1, L'\0');
    DWORD length = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
    if (length == 0 || length >= temp.size()) {
        return {};
    }
    static std::atomic<unsigned long> counter{0};
    const std::filesystem::path folder = std::filesystem::path(temp.data()) / L"Qiewer";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const std::wstring name = L"raw_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" + std::to_wstring(counter.fetch_add(1)) + L".preview";
    return (folder / name).wstring();
}

bool ReadFileLimited(
    const std::wstring& path,
    std::vector<BYTE>& output,
    std::size_t maximumBytes = kMaximumPreviewBytes) {
    output.clear();
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER size{};
    const bool valid = GetFileSizeEx(file, &size) && size.QuadPart > 0 &&
        static_cast<unsigned long long>(size.QuadPart) <=
            static_cast<unsigned long long>(maximumBytes);
    if (!valid) {
        CloseHandle(file);
        return false;
    }
    try {
        output.resize(static_cast<std::size_t>(size.QuadPart));
    } catch (...) {
        CloseHandle(file);
        output.clear();
        return false;
    }
    DWORD read = 0;
    std::size_t offset = 0;
    while (offset < output.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(output.size() - offset, 16u * 1024u * 1024u));
        if (!ReadFile(file, output.data() + offset, chunk, &read, nullptr) || read == 0) {
            output.clear();
            break;
        }
        offset += read;
    }
    CloseHandle(file);
    return !output.empty();
}

bool WriteBytes(const std::wstring& path, const BYTE* data, std::size_t size) {
    // RAW previews are rebuildable cache data. Do not force a durable flush.
    return WriteFileBytes(path, data, size);
}

bool WriteBytesAtomic(const std::wstring& path, const BYTE* data, std::size_t size) {
    AtomicWriteOptions options;
    options.moveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED;
    return WriteFileAtomically(path, data, size, options);
}

bool WritePreviewMetadata(
    const std::wstring& previewPath,
    RawWorkerPreviewSource previewSource,
    UINT containerOrientation,
    const void* payloadBytes,
    std::size_t payloadSize) {
    const std::wstring metaPath = PreviewMetadataPath(previewPath);
    if (metaPath.empty() || (!payloadBytes && payloadSize != 0u)) return false;
    RawPreviewMetaHeader header;
    header.previewSource = static_cast<std::uint32_t>(previewSource);
    header.containerOrientation = static_cast<std::uint32_t>(containerOrientation);
    header.payloadSize = static_cast<std::uint64_t>(payloadSize);
    header.payloadFnv1a = payloadSize == 0u ? 0ull : Fnv1a64(payloadBytes, payloadSize);
    return WriteBytesAtomic(metaPath, reinterpret_cast<const BYTE*>(&header), sizeof(header));
}

bool ReadPreviewMetadata(
    const std::wstring& previewPath,
    const std::vector<BYTE>& payloadBytes,
    RawWorkerPreviewSource& previewSourceOut,
    UINT& containerOrientationOut) {
    previewSourceOut = RawWorkerPreviewSource::Unknown;
    containerOrientationOut = 0u;
    const std::wstring metaPath = PreviewMetadataPath(previewPath);
    if (metaPath.empty()) return false;
    std::vector<BYTE> metaBytes;
    if (!ReadFileLimited(metaPath, metaBytes, sizeof(RawPreviewMetaHeader)) ||
        metaBytes.size() != sizeof(RawPreviewMetaHeader)) {
        return false;
    }
    RawPreviewMetaHeader header{};
    std::memcpy(&header, metaBytes.data(), sizeof(header));
    if (header.magic != 0x51524D31u || header.version != 1u ||
        header.payloadSize != payloadBytes.size() ||
        header.previewSource > static_cast<std::uint32_t>(RawWorkerPreviewSource::WicRawDeveloped)) {
        return false;
    }
    const std::uint64_t actualHash = payloadBytes.empty()
        ? 0ull : Fnv1a64(payloadBytes.data(), payloadBytes.size());
    if (header.payloadFnv1a != actualHash) return false;
    previewSourceOut = static_cast<RawWorkerPreviewSource>(header.previewSource);
    containerOrientationOut = header.containerOrientation;
    return true;
}

struct EmbeddedPreviewCandidate {
    std::size_t offset = 0;
    std::size_t length = 0;
    UINT width = 0;
    UINT height = 0;
    BYTE sofMarker = 0;
    BYTE precision = 0;
    BYTE components = 0;
    bool progressive = false;
    bool lossless = false;
};

UINT CandidateEdge(const EmbeddedPreviewCandidate& candidate) noexcept {
    return std::max(candidate.width, candidate.height);
}

bool IsJpegSofMarker(BYTE marker) noexcept {
    return (marker >= 0xC0 && marker <= 0xC3) ||
        (marker >= 0xC5 && marker <= 0xC7) ||
        (marker >= 0xC9 && marker <= 0xCB) ||
        (marker >= 0xCD && marker <= 0xCF);
}

bool IsProgressiveJpegSof(BYTE marker) noexcept {
    return marker == 0xC2 || marker == 0xC6 || marker == 0xCA || marker == 0xCE;
}

bool IsLosslessJpegSof(BYTE marker) noexcept {
    return marker == 0xC3 || marker == 0xC7 || marker == 0xCB || marker == 0xCF;
}

int PreviewDisplayRank(const EmbeddedPreviewCandidate& candidate) noexcept {
    if (candidate.length == 0u || candidate.width == 0u || candidate.height == 0u ||
        candidate.sofMarker == 0u || candidate.precision == 0u || candidate.components == 0u) {
        return 0;
    }
    // Sensor payloads in CR2/other RAW containers can themselves be lossless JPEG
    // (commonly SOF3, 12/14-bit, 1-2 components). They are not display previews.
    if (candidate.lossless || candidate.precision > 8u) return 0;
    if (candidate.components >= 3u && candidate.components <= 4u) return 3;
    if (candidate.components == 1u) return 2;
    return 1;
}

bool ParseJpegCandidate(
    const BYTE* bytes,
    std::size_t length,
    std::size_t offset,
    std::size_t maximumLength,
    EmbeddedPreviewCandidate& candidate,
    const std::function<bool()>& shouldCancel = {}) noexcept {
    ScopedPerformanceStage timing(PerformanceStage::RawEmbeddedCandidate);
    candidate = {};
    if (RawPreviewCancelled(shouldCancel)) return false;
    if (!bytes || offset > length || maximumLength < 4u || maximumLength > length - offset) return false;
    const BYTE* jpeg = bytes + offset;
    const std::size_t end = maximumLength;
    if (jpeg[0] != 0xFF || jpeg[1] != 0xD8) return false;

    candidate.offset = offset;
    std::size_t position = 2u;
    BYTE pendingMarker = 0u;
    bool havePendingMarker = false;
    std::size_t nextCancelPosition = 0u;

    while (position < end) {
        if (RawPreviewCancelled(shouldCancel)) return false;
        BYTE marker = 0u;
        if (havePendingMarker) {
            marker = pendingMarker;
            havePendingMarker = false;
        } else {
            if (position >= end || jpeg[position] != 0xFF) return false;
            while (position < end && jpeg[position] == 0xFF) {
                if (position >= nextCancelPosition) {
                    if (RawPreviewCancelled(shouldCancel)) return false;
                    nextCancelPosition = position + 64u * 1024u;
                }
                ++position;
            }
            if (position >= end) return false;
            marker = jpeg[position++];
        }

        if (marker == 0x00 || marker == 0xFF) return false;
        if (marker == 0xD9) {
            candidate.length = position;
            return candidate.sofMarker != 0u && candidate.width != 0u &&
                candidate.height != 0u && candidate.precision != 0u && candidate.components != 0u;
        }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
        if (marker == 0xD8) return false;
        if (position + 1u >= end) return false;

        const std::size_t segmentLength =
            (static_cast<std::size_t>(jpeg[position]) << 8u) | jpeg[position + 1u];
        if (segmentLength < 2u || segmentLength > end - position) return false;

        if (IsJpegSofMarker(marker)) {
            if (segmentLength < 8u) return false;
            candidate.sofMarker = marker;
            candidate.precision = jpeg[position + 2u];
            candidate.height =
                (static_cast<UINT>(jpeg[position + 3u]) << 8u) | jpeg[position + 4u];
            candidate.width =
                (static_cast<UINT>(jpeg[position + 5u]) << 8u) | jpeg[position + 6u];
            candidate.components = jpeg[position + 7u];
            candidate.progressive = IsProgressiveJpegSof(marker);
            candidate.lossless = IsLosslessJpegSof(marker);
            if (candidate.width == 0u || candidate.height == 0u || candidate.components == 0u) return false;
        }

        if (marker != 0xDA) {
            position += segmentLength;
            continue;
        }

        // Skip the SOS header, then parse entropy-coded bytes until a real marker.
        // APP/EXIF payload lengths above already skip nested thumbnail JPEGs, so an
        // inner FFD9 can never terminate the outer preview by accident.
        position += segmentLength;
        while (position < end) {
            if (RawPreviewCancelled(shouldCancel)) return false;
            const auto chunk = std::min<std::size_t>(end - position, 64u * 1024u);
            const auto found = static_cast<const BYTE*>(std::memchr(jpeg + position, 0xff, chunk));
            if (!found) {
                position += chunk;
                continue;
            }
            position = static_cast<std::size_t>(found - jpeg) + 1u;
            nextCancelPosition = position + 64u * 1024u;
            while (position < end && jpeg[position] == 0xFF) {
                if (position >= nextCancelPosition) {
                    if (RawPreviewCancelled(shouldCancel)) return false;
                    nextCancelPosition = position + 64u * 1024u;
                }
                ++position;
            }
            if (position >= end) return false;
            const BYTE entropyMarker = jpeg[position++];
            if (entropyMarker == 0x00 || (entropyMarker >= 0xD0 && entropyMarker <= 0xD7)) {
                continue;
            }
            if (entropyMarker == 0xD9) {
                candidate.length = position;
                return candidate.sofMarker != 0u && candidate.width != 0u &&
                    candidate.height != 0u && candidate.precision != 0u && candidate.components != 0u;
            }
            pendingMarker = entropyMarker;
            havePendingMarker = true;
            break;
        }
    }
    return false;
}

bool BetterPreviewCandidate(
    const EmbeddedPreviewCandidate& candidate,
    const EmbeddedPreviewCandidate& current,
    UINT requestedEdge) noexcept {
    const int candidateRank = PreviewDisplayRank(candidate);
    const int currentRank = PreviewDisplayRank(current);
    if (candidateRank == 0) return false;
    if (currentRank == 0) return true;
    if (candidateRank != currentRank) return candidateRank > currentRank;

    const UINT candidateEdge = CandidateEdge(candidate);
    const UINT currentEdge = CandidateEdge(current);
    if (candidateEdge != 0u && currentEdge != 0u && requestedEdge != 0u) {
        const bool candidateEnough = candidateEdge >= requestedEdge;
        const bool currentEnough = currentEdge >= requestedEdge;
        if (candidateEnough != currentEnough) return candidateEnough;
        if (candidateEnough) {
            if (candidateEdge != currentEdge) return candidateEdge < currentEdge;
        } else if (candidateEdge != currentEdge) {
            return candidateEdge > currentEdge;
        }
    } else if (candidateEdge != currentEdge) {
        return candidateEdge > currentEdge;
    }
    return candidate.length > current.length;
}

bool ReadU16(const BYTE* bytes, std::size_t length, std::size_t offset, bool littleEndian, std::uint16_t& value) {
    if (!bytes || offset > length || length - offset < 2u) return false;
    value = littleEndian
        ? static_cast<std::uint16_t>(bytes[offset] | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8u))
        : static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[offset]) << 8u) | bytes[offset + 1]);
    return true;
}

bool ReadU32(const BYTE* bytes, std::size_t length, std::size_t offset, bool littleEndian, std::uint32_t& value) {
    if (!bytes || offset > length || length - offset < 4u) return false;
    if (littleEndian) {
        value = static_cast<std::uint32_t>(bytes[offset]) |
            (static_cast<std::uint32_t>(bytes[offset + 1]) << 8u) |
            (static_cast<std::uint32_t>(bytes[offset + 2]) << 16u) |
            (static_cast<std::uint32_t>(bytes[offset + 3]) << 24u);
    } else {
        value = (static_cast<std::uint32_t>(bytes[offset]) << 24u) |
            (static_cast<std::uint32_t>(bytes[offset + 1]) << 16u) |
            (static_cast<std::uint32_t>(bytes[offset + 2]) << 8u) |
            static_cast<std::uint32_t>(bytes[offset + 3]);
    }
    return true;
}

std::size_t TiffTypeWidth(std::uint16_t type) {
    switch (type) {
        case 1: case 2: case 6: case 7: return 1u;
        case 3: case 8: return 2u;
        case 4: case 9: case 11: return 4u;
        case 5: case 10: case 12: return 8u;
        default: return 0u;
    }
}

bool ReadTiffUnsignedValue(
    const BYTE* bytes,
    std::size_t length,
    std::size_t tiffBase,
    std::size_t entryOffset,
    bool littleEndian,
    std::uint16_t type,
    std::uint32_t count,
    std::size_t index,
    std::uint32_t& value) {
    const std::size_t width = TiffTypeWidth(type);
    if (width == 0 || index >= count || (type != 1 && type != 3 && type != 4)) return false;
    if (count > std::numeric_limits<std::size_t>::max() / width) return false;
    const std::size_t bytesNeeded = static_cast<std::size_t>(count) * width;
    std::size_t dataOffset = entryOffset + 8u;
    if (bytesNeeded > 4u) {
        std::uint32_t relative = 0;
        if (!ReadU32(bytes, length, entryOffset + 8u, littleEndian, relative)) return false;
        if (relative > length || tiffBase > length - relative) return false;
        dataOffset = tiffBase + static_cast<std::size_t>(relative);
    }
    if (index > (std::numeric_limits<std::size_t>::max() - dataOffset) / width) return false;
    dataOffset += index * width;
    if (type == 1) {
        if (dataOffset >= length) return false;
        value = bytes[dataOffset];
        return true;
    }
    if (type == 3) {
        std::uint16_t shortValue = 0;
        if (!ReadU16(bytes, length, dataOffset, littleEndian, shortValue)) return false;
        value = shortValue;
        return true;
    }
    return ReadU32(bytes, length, dataOffset, littleEndian, value);
}

void ParseTiffPreviewCandidates(
    const BYTE* bytes,
    std::size_t length,
    std::size_t tiffBase,
    std::vector<EmbeddedPreviewCandidate>& candidates,
    UINT* containerOrientation,
    const std::function<bool()>& shouldCancel) {
    if (!bytes || tiffBase > length || length - tiffBase < 8u) return;
    const bool littleEndian = bytes[tiffBase] == 'I' && bytes[tiffBase + 1] == 'I';
    const bool bigEndian = bytes[tiffBase] == 'M' && bytes[tiffBase + 1] == 'M';
    if (!littleEndian && !bigEndian) return;
    std::uint16_t magic = 0;
    if (!ReadU16(bytes, length, tiffBase + 2u, littleEndian, magic) || magic != 42u) return;
    std::uint32_t firstIfd = 0;
    if (!ReadU32(bytes, length, tiffBase + 4u, littleEndian, firstIfd)) return;

    std::vector<std::uint32_t> pending;
    pending.push_back(firstIfd);
    std::vector<std::uint32_t> visited;
    while (!pending.empty() && visited.size() < 64u) {
        if (RawPreviewCancelled(shouldCancel)) return;
        const std::uint32_t relativeIfd = pending.back();
        pending.pop_back();
        if (relativeIfd == 0 || std::find(visited.begin(), visited.end(), relativeIfd) != visited.end()) continue;
        visited.push_back(relativeIfd);
        if (relativeIfd > length || tiffBase > length - relativeIfd) continue;
        const std::size_t ifd = tiffBase + relativeIfd;
        std::uint16_t entryCount = 0;
        if (!ReadU16(bytes, length, ifd, littleEndian, entryCount)) continue;
        if (entryCount > 4096u) continue;
        const std::size_t entriesStart = ifd + 2u;
        if (entriesStart > length || static_cast<std::size_t>(entryCount) > (length - entriesStart) / 12u) continue;

        std::uint32_t jpegOffset = 0;
        std::uint32_t jpegLength = 0;
        for (std::size_t index = 0; index < entryCount; ++index) {
            if ((index & 63u) == 0u && RawPreviewCancelled(shouldCancel)) return;
            const std::size_t entry = entriesStart + index * 12u;
            std::uint16_t tag = 0;
            std::uint16_t type = 0;
            std::uint32_t count = 0;
            if (!ReadU16(bytes, length, entry, littleEndian, tag) ||
                !ReadU16(bytes, length, entry + 2u, littleEndian, type) ||
                !ReadU32(bytes, length, entry + 4u, littleEndian, count)) {
                continue;
            }
            std::uint32_t value = 0;
            if (tag == 0x0112u && containerOrientation && *containerOrientation == 0u &&
                ReadTiffUnsignedValue(bytes, length, tiffBase, entry, littleEndian, type, count, 0u, value) &&
                value >= 1u && value <= 8u) {
                // RAW container orientation belongs to the same TIFF/IFD metadata
                // walk that discovers embedded previews. Capture it here so the
                // UI first-frame path never has to reopen the RAW through WIC.
                *containerOrientation = static_cast<UINT>(value);
            } else if (tag == 0x0201u && ReadTiffUnsignedValue(bytes, length, tiffBase, entry, littleEndian, type, count, 0u, value)) {
                jpegOffset = value;
            } else if (tag == 0x0202u && ReadTiffUnsignedValue(bytes, length, tiffBase, entry, littleEndian, type, count, 0u, value)) {
                jpegLength = value;
            } else if (tag == 0x014Au || tag == 0x8769u || tag == 0x8825u) {
                const std::uint32_t limit = std::min<std::uint32_t>(count, 64u);
                for (std::uint32_t item = 0; item < limit; ++item) {
                    if (ReadTiffUnsignedValue(bytes, length, tiffBase, entry, littleEndian, type, count, item, value) && value != 0u) {
                        pending.push_back(value);
                    }
                }
            }
        }

        if (jpegOffset != 0u && jpegLength >= 32u * 1024u && jpegLength <= kMaximumPreviewBytes &&
            jpegOffset <= length && tiffBase <= length - jpegOffset) {
            const std::size_t absolute = tiffBase + static_cast<std::size_t>(jpegOffset);
            const std::size_t candidateLength = static_cast<std::size_t>(jpegLength);
            if (absolute <= length && candidateLength <= length - absolute &&
                candidateLength >= 2u && bytes[absolute] == 0xFF && bytes[absolute + 1] == 0xD8) {
                EmbeddedPreviewCandidate candidate{};
                if (ParseJpegCandidate(bytes, length, absolute, candidateLength, candidate, shouldCancel)) {
                    // TIFF tags define the authoritative allocation. Keep that
                    // bounded length even if trailing padding follows the EOI.
                    candidate.length = std::min(candidate.length, candidateLength);
                    candidates.push_back(candidate);
                }
            }
        }

        const std::size_t nextOffsetPosition = entriesStart + static_cast<std::size_t>(entryCount) * 12u;
        std::uint32_t nextIfd = 0;
        if (ReadU32(bytes, length, nextOffsetPosition, littleEndian, nextIfd) && nextIfd != 0u) {
            pending.push_back(nextIfd);
        }
    }
}

bool FindStructuredEmbeddedPreview(
    const BYTE* bytes,
    std::size_t length,
    UINT requestedEdge,
    EmbeddedPreviewCandidate& best,
    UINT* containerOrientation,
    const std::function<bool()>& shouldCancel) {
    if (!bytes || length < 8u) return false;
    std::vector<EmbeddedPreviewCandidate> candidates;
    const std::size_t headerSearch = std::min<std::size_t>(length, 1024u * 1024u);
    for (std::size_t offset = 0; offset + 8u <= headerSearch; ++offset) {
        if ((offset & 4095u) == 0u && RawPreviewCancelled(shouldCancel)) return false;
        const bool tiffHeader =
            ((bytes[offset] == 'I' && bytes[offset + 1] == 'I' && bytes[offset + 2] == 42 && bytes[offset + 3] == 0) ||
             (bytes[offset] == 'M' && bytes[offset + 1] == 'M' && bytes[offset + 2] == 0 && bytes[offset + 3] == 42));
        if (!tiffHeader) continue;
        ParseTiffPreviewCandidates(bytes, length, offset, candidates, containerOrientation, shouldCancel);
        offset += 3u;
    }
    for (const auto& candidate : candidates) {
        if (BetterPreviewCandidate(candidate, best, requestedEdge)) best = candidate;
    }
    return best.length > 0u;
}

bool ExtractEmbeddedJpegToBytes(
    const std::wstring& source,
    std::vector<BYTE>& output,
    UINT requestedEdge = 0u,
    const std::function<bool()>& shouldCancel = {},
    UINT* actualEdge = nullptr,
    UINT* containerOrientation = nullptr) {
    output.clear();
    if (actualEdge) *actualEdge = 0u;
    if (containerOrientation) *containerOrientation = 0u;
    if (RawPreviewCancelled(shouldCancel)) return false;
    requestedEdge = requestedEdge == 0u ? 0u : NormalizeRawPreviewEdge(requestedEdge);
    HANDLE file = CreateFileW(
        source.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart <= 0 ||
        static_cast<unsigned long long>(fileSize.QuadPart) > std::numeric_limits<std::size_t>::max()) {
        CloseHandle(file);
        return false;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
        CloseHandle(file);
        return false;
    }
    const BYTE* bytes = static_cast<const BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    if (!bytes) {
        CloseHandle(mapping);
        CloseHandle(file);
        return false;
    }

    const std::size_t length = static_cast<std::size_t>(fileSize.QuadPart);
    struct MappedPreviewScope {
        const BYTE* bytes;
        HANDLE mapping;
        HANDLE file;
        ~MappedPreviewScope() {
            UnmapViewOfFile(bytes);
            CloseHandle(mapping);
            CloseHandle(file);
        }
    } mappedPreview{bytes, mapping, file};
    EmbeddedPreviewCandidate best{};
    {
        ScopedPerformanceStage timing(PerformanceStage::RawEmbeddedStructured);
        FindStructuredEmbeddedPreview(bytes, length, requestedEdge, best, containerOrientation, shouldCancel);
    }

    auto enough = [&]() noexcept {
        return requestedEdge != 0u && PreviewDisplayRank(best) >= 3 &&
            CandidateEdge(best) >= requestedEdge;
    };
    auto scan = [&](std::size_t begin, std::size_t end) {
        begin = std::min(begin, length);
        end = std::min(end, length);
        std::size_t position = begin;
        while (position + 1u < end) {
            if (RawPreviewCancelled(shouldCancel)) return;
            const std::size_t remaining = end - position - 1u;
            // Bound each SOI search chunk so superseded RAW navigation can stop
            // after at most ~1 MiB of additional demand-paged scanning.
            const std::size_t chunk = std::min<std::size_t>(remaining, 1024u * 1024u);
            const void* found = memchr(bytes + position, 0xFF, chunk);
            if (!found && chunk < remaining) {
                position += chunk;
                continue;
            }
            if (!found) break;
            position = static_cast<const BYTE*>(found) - bytes;
            if (bytes[position + 1u] != 0xD8) {
                ++position;
                continue;
            }

            const std::size_t available = std::min<std::size_t>(
                length - position, kMaximumPreviewBytes);
            EmbeddedPreviewCandidate candidate{};
            if (available >= 32u * 1024u &&
                ParseJpegCandidate(bytes, length, position, available, candidate, shouldCancel)) {
                if (candidate.length >= 32u * 1024u &&
                    BetterPreviewCandidate(candidate, best, requestedEdge)) {
                    best = candidate;
                }
                // A parsed outer JPEG owns any nested EXIF thumbnail bytes. Jump to
                // its real EOI so the nested SOI/EOI pair cannot be reconsidered.
                position += std::max<std::size_t>(2u, candidate.length);
                continue;
            }
            position += 2u;
        }
    };

    // Only a full-colour structured preview that already satisfies the viewport
    // is authoritative enough to skip the bounded scan. A grayscale DNG preview
    // must not suppress a larger RGB JPEG found later in the container.
    if (!RawPreviewCancelled(shouldCancel) && !enough()) {
        ScopedPerformanceStage timing(PerformanceStage::RawEmbeddedHeadScan);
        scan(0u, std::min(length, kFastHeadBytes));
    }
    if (!RawPreviewCancelled(shouldCancel) && !enough() && length > kFastHeadBytes) {
        ScopedPerformanceStage timing(PerformanceStage::RawEmbeddedTailScan);
        scan(length > kFastTailBytes ? length - kFastTailBytes : 0u, length);
    }
    if (!RawPreviewCancelled(shouldCancel) && (!best.length || !enough()) && length <= 512u * 1024u * 1024u) {
        ScopedPerformanceStage timing(PerformanceStage::RawEmbeddedFullScan);
        // Memory mapping is demand-paged. A full scan is reserved for files
        // whose structured/fast scans did not provide a sufficiently large preview.
        scan(0u, length);
    }

    bool copied = false;
    if (!RawPreviewCancelled(shouldCancel) && best.length > 0u &&
        best.offset <= length && best.length <= length - best.offset) {
        try {
            ScopedPerformanceStage timing(PerformanceStage::RawEmbeddedCopy);
            output.resize(best.length);
            std::size_t copiedBytes = 0u;
            while (copiedBytes < best.length && !RawPreviewCancelled(shouldCancel)) {
                const auto chunk = std::min<std::size_t>(best.length - copiedBytes, 1024u * 1024u);
                std::memcpy(output.data() + copiedBytes, bytes + best.offset + copiedBytes, chunk);
                copiedBytes += chunk;
            }
            copied = copiedBytes == best.length && !RawPreviewCancelled(shouldCancel);
            if (copied && actualEdge) *actualEdge = CandidateEdge(best);
            if (!copied) output.clear();
            if (copied && fasticc::VerboseDiagnosticsEnabled()) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"RAW_CANDIDATE",
                    L"selected " + std::to_wstring(best.width) + L"x" +
                    std::to_wstring(best.height) + L" precision=" +
                    std::to_wstring(best.precision) + L" components=" +
                    std::to_wstring(best.components) + L" sof=0x" +
                    [&]() {
                        wchar_t marker[8]{};
                        swprintf_s(marker, L"%02X", static_cast<unsigned>(best.sofMarker));
                        return std::wstring(marker);
                    }() + L" rank=" + std::to_wstring(PreviewDisplayRank(best)) +
                    L" requestedEdge=" + std::to_wstring(requestedEdge) +
                    L" offset=" + std::to_wstring(best.offset) +
                    L" bytes=" + std::to_wstring(best.length) + L" path=" + source);
            }
        } catch (...) {
            copied = false;
            output.clear();
        }
    }
    if (!copied) {
        if (actualEdge) *actualEdge = 0u;
        if (containerOrientation) *containerOrientation = 0u;
    }
    return copied;
}


UINT ReadRawExifOrientation(IWICBitmapFrameDecode* frame) {
    if (!frame) return 1u;
    IWICMetadataQueryReader* reader = nullptr;
    if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader) return 1u;
    static const wchar_t* kQueries[] = {
        L"/app1/ifd/{ushort=274}",
        L"/ifd/{ushort=274}",
        L"/xmp/tiff:Orientation"};
    UINT orientation = 1u;
    for (const wchar_t* query : kQueries) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(reader->GetMetadataByName(query, &value))) {
            switch (value.vt) {
                case VT_UI1: orientation = value.bVal; break;
                case VT_UI2: orientation = value.uiVal; break;
                case VT_UI4: orientation = value.ulVal; break;
                case VT_I1: orientation = static_cast<UINT>(value.cVal); break;
                case VT_I2: orientation = static_cast<UINT>(value.iVal); break;
                case VT_I4: orientation = static_cast<UINT>(value.lVal); break;
                default: orientation = 1u; break;
            }
        }
        PropVariantClear(&value);
        if (orientation >= 1u && orientation <= 8u) break;
        orientation = 1u;
    }
    reader->Release();
    return orientation;
}

bool PreferLegacyLibRawProductionForSource(const std::wstring& source) noexcept {
    try {
        const std::wstring extension = std::filesystem::path(source).extension().wstring();
        // Sony ARW is kept on LibRaw's mature production colour pipeline until
        // the custom RawCore path has an ARW-specific visual/reference corpus.
        // Real-machine acceptance found model-dependent magenta corruption in
        // ARW full renders while the embedded JPEG remained visually correct.
        return _wcsicmp(extension.c_str(), L".arw") == 0;
    } catch (...) {
        return false;
    }
}


using LibRawDataOpaque = libraw_data_t;
// ABI mirror for LibRaw 0.22.2 libraw_processed_image_t. Keep this in
// lock-step with the pinned runtime in CMakeLists.txt; using the wrong offsets
// corrupts data_size/pixel access even though the code still compiles.
struct LibRawProcessedImage {
    int type;
    unsigned short height;
    unsigned short width;
    unsigned short colors;
    unsigned short bits;
    unsigned int dataSize;
    unsigned char data[1];
};
static_assert(offsetof(LibRawProcessedImage, dataSize) == 12u);
static_assert(offsetof(LibRawProcessedImage, data) == 16u);

struct LibRawApi {
    HMODULE module = nullptr;
    using InitFn = LibRawDataOpaque* (__cdecl*)(unsigned int);
    using OpenWFileFn = int (__cdecl*)(LibRawDataOpaque*, const wchar_t*);
    using UnpackFn = int (__cdecl*)(LibRawDataOpaque*);
    using SetIntFn = void (__cdecl*)(LibRawDataOpaque*, int);
    using GetCamMulFn = float (__cdecl*)(LibRawDataOpaque*, int);
    using SetUserMulFn = void (__cdecl*)(LibRawDataOpaque*, int, float);
    using VersionNumberFn = int (__cdecl*)();
    using ProcessFn = int (__cdecl*)(LibRawDataOpaque*);
    using MakeMemFn = LibRawProcessedImage* (__cdecl*)(LibRawDataOpaque*, int*);
    using ClearMemFn = void (__cdecl*)(LibRawProcessedImage*);
    using CloseFn = void (__cdecl*)(LibRawDataOpaque*);

    InitFn init = nullptr;
    OpenWFileFn openWFile = nullptr;
    UnpackFn unpack = nullptr;
    SetIntFn setDemosaic = nullptr;
    SetIntFn setOutputColor = nullptr;
    SetIntFn setOutputBps = nullptr;
    SetIntFn setNoAutoBright = nullptr;
    GetCamMulFn getCamMul = nullptr;
    SetUserMulFn setUserMul = nullptr;
    VersionNumberFn versionNumber = nullptr;
    ProcessFn process = nullptr;
    MakeMemFn makeMemImage = nullptr;
    ClearMemFn clearMem = nullptr;
    CloseFn close = nullptr;

    ~LibRawApi() {
        if (module) FreeLibrary(module);
    }

    template <typename T>
    bool LoadProc(T& target, const char* name) noexcept {
        target = reinterpret_cast<T>(GetProcAddress(module, name));
        return target != nullptr;
    }

    bool Load() noexcept {
        std::filesystem::path executable(ExecutablePath());
        if (executable.empty()) return false;
        const std::wstring dllPath = (executable.parent_path() / L"libraw.dll").wstring();
        module = LoadLibraryExW(dllPath.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) return false;
        return LoadProc(init, "libraw_init") &&
            LoadProc(openWFile, "libraw_open_wfile") &&
            LoadProc(unpack, "libraw_unpack") &&
            LoadProc(setDemosaic, "libraw_set_demosaic") &&
            LoadProc(setOutputColor, "libraw_set_output_color") &&
            LoadProc(setOutputBps, "libraw_set_output_bps") &&
            LoadProc(setNoAutoBright, "libraw_set_no_auto_bright") &&
            LoadProc(getCamMul, "libraw_get_cam_mul") &&
            LoadProc(setUserMul, "libraw_set_user_mul") &&
            LoadProc(versionNumber, "libraw_versionNumber") &&
            LoadProc(process, "libraw_dcraw_process") &&
            LoadProc(makeMemImage, "libraw_dcraw_make_mem_image") &&
            LoadProc(clearMem, "libraw_dcraw_clear_mem") &&
            LoadProc(close, "libraw_close");
    }
};

bool EncodeLibRawBitmapToMemory(
    const LibRawProcessedImage& image,
    UINT orientation,
    std::vector<BYTE>& outBytes) {
    outBytes.clear();
    if (image.width == 0u || image.height == 0u || image.bits != 8u ||
        image.colors != 3u) {
        return false;
    }
    const std::size_t pixelCount = static_cast<std::size_t>(image.width) * image.height;
    if (pixelCount == 0u || pixelCount > kMaximumFullRawBytes / 3u) return false;
    const std::size_t inputBytes = pixelCount * image.colors;
    if (image.dataSize < inputBytes) return false;
    orientation = qiewer::raw::NormalizeRawOrientation(orientation);
    const auto oriented = qiewer::raw::OrientedRawDimensions(image.width, image.height, orientation);
    const std::size_t stride = (static_cast<std::size_t>(oriented.width) * 3u + 3u) & ~std::size_t(3u);
    const std::size_t bitmapBytes = stride * oriented.height;
    if (bitmapBytes == 0u || bitmapBytes > kMaximumFullRawBytes) return false;

    BITMAPFILEHEADER fileHeader{};
    BITMAPINFOHEADER infoHeader{};
    fileHeader.bfType = 0x4D42u;
    fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    const std::uint64_t totalBytes = static_cast<std::uint64_t>(fileHeader.bfOffBits) + bitmapBytes;
    if (totalBytes > std::numeric_limits<DWORD>::max() || totalBytes > kMaximumFullRawBytes) return false;
    fileHeader.bfSize = static_cast<DWORD>(totalBytes);
    infoHeader.biSize = sizeof(BITMAPINFOHEADER);
    infoHeader.biWidth = static_cast<LONG>(oriented.width);
    infoHeader.biHeight = -static_cast<LONG>(oriented.height);
    infoHeader.biPlanes = 1u;
    infoHeader.biBitCount = 24u;
    infoHeader.biCompression = BI_RGB;
    infoHeader.biSizeImage = static_cast<DWORD>(bitmapBytes);

    try {
        outBytes.resize(static_cast<std::size_t>(totalBytes));
    } catch (...) {
        outBytes.clear();
        return false;
    }
    const std::size_t headerBytes = sizeof(fileHeader) + sizeof(infoHeader);
    std::memcpy(outBytes.data(), &fileHeader, sizeof(fileHeader));
    std::memcpy(outBytes.data() + sizeof(fileHeader), &infoHeader, sizeof(infoHeader));
    const std::size_t pixelRowBytes = static_cast<std::size_t>(oriented.width) * 3u;
    const std::size_t padBytes = stride - pixelRowBytes;
    for (std::uint32_t y = 0u; y < oriented.height; ++y) {
        unsigned char* row = outBytes.data() + headerBytes + static_cast<std::size_t>(y) * stride;
        for (std::uint32_t x = 0u; x < oriented.width; ++x) {
            const auto sourcePoint = qiewer::raw::MapOrientedRawPixelToSource(
                x, y, image.width, image.height, orientation);
            const std::size_t in =
                (static_cast<std::size_t>(sourcePoint.y) * image.width + sourcePoint.x) * image.colors;
            const std::size_t out = static_cast<std::size_t>(x) * 3u;
            row[out + 0u] = image.data[in + 2u];
            row[out + 1u] = image.data[in + 1u];
            row[out + 2u] = image.data[in + 0u];
        }
        if (padBytes != 0u) std::memset(row + pixelRowBytes, 0, padBytes);
    }
    return true;
}

bool WriteLibRawBitmap(
    const std::wstring& outputPath,
    const LibRawProcessedImage& image,
    UINT orientation) {
    std::vector<BYTE> bytes;
    if (!EncodeLibRawBitmapToMemory(image, orientation, bytes) || bytes.empty()) return false;

    const HANDLE file = CreateFileW(outputPath.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    const BYTE* cursor = bytes.data();
    std::size_t remaining = bytes.size();
    while (remaining != 0u) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 2u * 1024u * 1024u));
        DWORD written = 0u;
        if (!WriteFile(file, cursor, chunk, &written, nullptr) || written == 0u) {
            ok = false;
            break;
        }
        cursor += written;
        remaining -= written;
    }
    CloseHandle(file);
    if (!ok) DeleteFileW(outputPath.c_str());
    return ok;
}

enum class LibRawRenderProfile : std::uint8_t {
    Full,
    BoundedColorDraft,
};

HRESULT DecodeLibRawInternal(
    const std::wstring& source,
    const std::wstring& outputPath,
    LibRawRenderProfile profile,
    std::vector<BYTE>* outMemoryBytes = nullptr) {
    if (outMemoryBytes) outMemoryBytes->clear();
    auto logRawMetadata = [&](const rawcore::RawCoreInputDiagnostics& input, const char* detail) {
        if (!fasticc::VerboseDiagnosticsEnabled()) return;
        const wchar_t* wbSource = input.cameraWhiteBalanceValid ? L"camera" :
            (input.fallbackWhiteBalanceValid ? L"pre_mul" : L"neutral");
        const wchar_t* rawType = input.classicBayer ? L"bayer" :
            (input.cfaFilters == 0u ? L"linear_or_non_bayer" : L"unsupported_cfa");
        std::wstring detailWide;
        if (detail) {
            while (*detail) detailWide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*detail++)));
        }
        fasticc::AppendDiagnosticLogVerbose(
            L"RAW_METADATA",
            L"type=" + std::wstring(rawType) +
            L" cfaFilters=" + std::to_wstring(input.cfaFilters) +
            L" colors=" + std::to_wstring(input.colors) +
            L" wbSource=" + std::wstring(wbSource) +
            L" matrixSource=" + std::wstring(input.cameraMatrixUsable ? L"libraw-rgb_cam" : L"unavailable") +
            L" detail=" + detailWide + L" path=" + source);
    };
    LibRawApi api;
    if (!api.Load()) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    // Accessing params.half_size is ABI-sensitive. The project pins the header
    // and deployed DLL to 0.22.2; refuse the bounded profile if the deployed
    // runtime differs instead of writing through an unverified structure.
    if (profile == LibRawRenderProfile::BoundedColorDraft &&
        api.versionNumber() != LIBRAW_VERSION) {
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    LibRawDataOpaque* raw = api.init(0u);
    if (!raw) return E_OUTOFMEMORY;
    int error = api.openWFile(raw, source.c_str());
    if (error == 0) error = api.unpack(raw);
    // RawCore operates on the unrotated sensor raster, so its bitmap adapter
    // needs LibRaw's own RAW orientation. WIC container metadata can disagree
    // with the RAW decode authority for some camera files.
    const UINT sourceOrientation = rawcore::LibRawSourceOrientation(raw);
    const bool rawCoreShadowEnabled = rawcore::IsRawCoreShadowEnabled();
    const bool preferLegacyProduction = PreferLegacyLibRawProductionForSource(source);
    rawcore::RawCoreShadowSnapshot rawCoreShadow;
    if (error == 0 && rawCoreShadowEnabled) {
        rawcore::RunRawCoreShadow(raw, rawCoreShadow);
        logRawMetadata(rawCoreShadow.input, rawCoreShadow.detail.c_str());
    }

    // PR06: New RawCore owns Full RAW production for supported Bayer inputs.
    // Explicit Shadow keeps the PR05 comparison contract on the old production
    // path; forced legacy, unsupported input, injected failure, or adapter write
    // failure all fall through to the unchanged LibRaw production path below.
    if (error == 0 && profile == LibRawRenderProfile::Full &&
        !rawCoreShadowEnabled && !rawcore::IsRawCoreLegacyForced() &&
        !preferLegacyProduction) {
        rawcore::RawCoreProductionSnapshot rawCoreProduction;
        rawcore::RunRawCoreProduction(raw, rawCoreProduction);
        logRawMetadata(rawCoreProduction.input, rawCoreProduction.detail.c_str());
        if (rawCoreProduction.status == qiewer::raw::RawCoreStatus::Ok) {
            const bool producedOk = outMemoryBytes
                ? rawcore::EncodeRawCoreLegacyBitmapToMemory(
                    rawCoreProduction.result, sourceOrientation, *outMemoryBytes)
                : rawcore::WriteRawCoreLegacyBitmap(
                    outputPath, rawCoreProduction.result, sourceOrientation);
            if (producedOk) {
                api.close(raw);
                return S_OK;
            }
        }
    }

    if (error == 0) {
        if (preferLegacyProduction && fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"RAW_METADATA", L"route=libraw-legacy-arw reason=arw-visual-safety path=" + source);
        }
        // Both profiles retain the production sRGB / camera-WB path. The draft
        // differs only in LibRaw's documented half-size sensor development; it
        // is not a full render followed by a Qiewer resize.
        if (profile == LibRawRenderProfile::BoundedColorDraft) {
            raw->params.half_size = 1;
            api.setDemosaic(raw, 0);
        } else {
            api.setDemosaic(raw, 3);
        }
        api.setOutputColor(raw, 1);
        api.setOutputBps(raw, 8);
        api.setNoAutoBright(raw, 0);
        std::array<float, 4> multipliers{};
        for (int channel = 0; channel < 4; ++channel) {
            multipliers[static_cast<std::size_t>(channel)] = api.getCamMul(raw, channel);
        }
        if (qiewer::raw::NormalizeCameraWhiteBalance(multipliers)) {
            for (int channel = 0; channel < 4; ++channel) {
                api.setUserMul(raw, channel, multipliers[static_cast<std::size_t>(channel)]);
            }
        }
        error = api.process(raw);
    }

    LibRawProcessedImage* image = nullptr;
    int memoryError = 0;
    if (error == 0) {
        image = api.makeMemImage(raw, &memoryError);
        if (!image) error = memoryError != 0 ? memoryError : -1;
    }
    if (image && rawCoreShadow.attempted) {
        rawcore::CompleteRawCoreShadow(
            source,
            rawCoreShadow,
            image->width,
            image->height,
            image->colors,
            image->bits,
            image->data,
            image->dataSize);
    }
    // dcraw_make_mem_image is an output-stage API: LibRaw has already applied
    // imgdata.sizes.flip/user_flip to this raster. Applying sourceOrientation a
    // second time here double-rotates portrait RAWs on legacy/fallback routes.
    const bool written = error == 0 && image && (outMemoryBytes
        ? EncodeLibRawBitmapToMemory(*image, 1u, *outMemoryBytes)
        : WriteLibRawBitmap(outputPath, *image, 1u));
    if (image) api.clearMem(image);
    api.close(raw);
    if (!written) {
        if (!outMemoryBytes && !outputPath.empty()) DeleteFileW(outputPath.c_str());
        if (outMemoryBytes) outMemoryBytes->clear();
        return error == 0 ? E_FAIL : HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    return S_OK;
}

HRESULT DecodeLibRawToFile(
    const std::wstring& source,
    const std::wstring& outputPath,
    LibRawRenderProfile profile) {
    return DecodeLibRawInternal(source, outputPath, profile, nullptr);
}

HRESULT DecodeLibRawFullToFile(const std::wstring& source, const std::wstring& outputPath) {
    return DecodeLibRawToFile(source, outputPath, LibRawRenderProfile::Full);
}

bool FormatLibRawShootingMetadataBytes(const std::wstring& source, std::vector<BYTE>& outBytes) {
    outBytes.clear();
    LibRawApi api;
    if (!api.Load()) return false;
    std::unique_ptr<LibRawDataOpaque, LibRawApi::CloseFn> raw(api.init(0u), api.close);
    if (!raw || api.openWFile(raw.get(), source.c_str()) != 0) return false;
    const auto text = [](const auto& field) {
        return ShootingMetadataText(std::string_view(field, strnlen_s(field, std::size(field))));
    };
    const auto& fields = raw->other;
    const ShootingMetadata info{
        ShootingCameraName(text(raw->idata.make), text(raw->idata.model)),
        text(raw->lens.Lens), fields.focal_len, fields.aperture, fields.shutter, fields.iso_speed};
    auto display = FormatShootingMetadata(info);
    // The existing isolated metadata request has already opened the RAW.
    // Do not unpack pixels or start another decoder merely to get geometry.
    if (api.versionNumber() == LIBRAW_VERSION)
        qiewer::raw::AppendRawDimensionsTrailer(display,qiewer::raw::LibRawOpenedDimensions(
            raw->sizes.width,raw->sizes.height,raw->sizes.flip));
    if (display.empty()) return false;
    const std::size_t bytes = display.size() * sizeof(wchar_t);
    outBytes.resize(bytes);
    std::memcpy(outBytes.data(), display.data(), bytes);
    return true;
}

bool ReadLibRawShootingMetadataToFile(const std::wstring& source, const std::wstring& outputPath) {
    std::vector<BYTE> bytes;
    return FormatLibRawShootingMetadataBytes(source, bytes) &&
        WriteBytes(outputPath, bytes.data(), bytes.size());
}

HRESULT DecodeLibRawColorDraftToFile(const std::wstring& source, const std::wstring& outputPath) {
    return DecodeLibRawToFile(source, outputPath, LibRawRenderProfile::BoundedColorDraft);
}

WICBitmapTransformOptions RawOrientationToTransform(UINT orientation) noexcept {
    switch (orientation) {
        case 2u: return WICBitmapTransformFlipHorizontal;
        case 3u: return WICBitmapTransformRotate180;
        case 4u: return WICBitmapTransformFlipVertical;
        case 5u: return static_cast<WICBitmapTransformOptions>(
            WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6u: return WICBitmapTransformRotate90;
        case 7u: return static_cast<WICBitmapTransformOptions>(
            WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 8u: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
    }
}

HRESULT DecodeWicRawFullInternal(
    const std::wstring& source,
    const std::wstring& outputPath,
    std::vector<BYTE>* outMemoryBytes = nullptr) {
    if (outMemoryBytes) outMemoryBytes->clear();
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICDevelopRaw* developRaw = nullptr;
    IWICColorContext* srgb = nullptr;
    IWICBitmapFlipRotator* rotator = nullptr;
    IWICFormatConverter* converter = nullptr;
    IWICStream* fileStream = nullptr;
    IStream* memStream = nullptr;
    IStream* encodeStream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* outputFrame = nullptr;
    IPropertyBag2* properties = nullptr;

    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) {
        hr = factory->CreateDecoderFromFilename(
            source.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
    }
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0u, &frame);
    if (SUCCEEDED(hr)) hr = frame->QueryInterface(IID_PPV_ARGS(&developRaw));
    if (SUCCEEDED(hr) && developRaw) {
        developRaw->LoadParameterSet(WICAsShotParameterSet);
        hr = developRaw->SetRenderMode(WICRawRenderModeBestQuality);
        if (SUCCEEDED(hr) && SUCCEEDED(factory->CreateColorContext(&srgb)) && srgb &&
            SUCCEEDED(srgb->InitializeFromExifColorSpace(1u))) {
            developRaw->SetDestinationColorContext(srgb);
        }
    }

    IWICBitmapSource* orientedSource = developRaw;
    const WICBitmapTransformOptions transform = RawOrientationToTransform(ReadRawExifOrientation(frame));
    if (SUCCEEDED(hr) && transform != WICBitmapTransformRotate0) {
        hr = factory->CreateBitmapFlipRotator(&rotator);
        if (SUCCEEDED(hr)) hr = rotator->Initialize(developRaw, transform);
        if (SUCCEEDED(hr)) orientedSource = rotator;
    }

    UINT width = 0u;
    UINT height = 0u;
    if (SUCCEEDED(hr) && orientedSource) hr = orientedSource->GetSize(&width, &height);
    if (SUCCEEDED(hr) && (width == 0u || height == 0u)) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr)) {
        hr = converter->Initialize(
            orientedSource,
            GUID_WICPixelFormat24bppBGR,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr)) {
        if (outMemoryBytes) {
            hr = CreateStreamOnHGlobal(nullptr, TRUE, &memStream);
            encodeStream = memStream;
        } else {
            hr = factory->CreateStream(&fileStream);
            if (SUCCEEDED(hr)) hr = fileStream->InitializeFromFilename(outputPath.c_str(), GENERIC_WRITE);
            encodeStream = fileStream;
        }
    }
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatBmp, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(encodeStream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&outputFrame, &properties);
    if (SUCCEEDED(hr)) hr = outputFrame->Initialize(properties);
    if (SUCCEEDED(hr)) hr = outputFrame->SetSize(width, height);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr)) hr = outputFrame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && !IsEqualGUID(format, GUID_WICPixelFormat24bppBGR)) {
        hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    if (SUCCEEDED(hr)) hr = outputFrame->WriteSource(converter, nullptr);
    if (SUCCEEDED(hr)) hr = outputFrame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (SUCCEEDED(hr) && outMemoryBytes && memStream) {
        STATSTG stat{};
        HGLOBAL hglobal = nullptr;
        if (SUCCEEDED(memStream->Stat(&stat, STATFLAG_NONAME)) &&
            SUCCEEDED(GetHGlobalFromStream(memStream, &hglobal)) &&
            hglobal && stat.cbSize.QuadPart > 0u &&
            stat.cbSize.QuadPart <= kMaximumFullRawBytes) {
            void* locked = GlobalLock(hglobal);
            if (locked) {
                try {
                    outMemoryBytes->resize(static_cast<std::size_t>(stat.cbSize.QuadPart));
                    std::memcpy(outMemoryBytes->data(), locked, outMemoryBytes->size());
                } catch (...) {
                    outMemoryBytes->clear();
                    hr = E_OUTOFMEMORY;
                }
                GlobalUnlock(hglobal);
            } else {
                hr = E_FAIL;
            }
        } else if (SUCCEEDED(hr)) {
            hr = E_FAIL;
        }
    }

    if (properties) properties->Release();
    if (outputFrame) outputFrame->Release();
    if (encoder) encoder->Release();
    if (fileStream) fileStream->Release();
    if (memStream) memStream->Release();
    if (converter) converter->Release();
    if (rotator) rotator->Release();
    if (srgb) srgb->Release();
    if (developRaw) developRaw->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (hr == E_NOINTERFACE) {
        hr = WINCODEC_ERR_COMPONENTNOTFOUND;
    }
    if (FAILED(hr) && !outMemoryBytes && !outputPath.empty()) DeleteFileW(outputPath.c_str());
    return hr;
}

HRESULT DecodeWicRawFullToFile(const std::wstring& source, const std::wstring& outputPath) {
    return DecodeWicRawFullInternal(source, outputPath, nullptr);
}



// Long-lived RAW worker servers were intentionally removed.  Embedded previews
// are parsed in-process and the rare Shell/vendor fallback uses one kill-on-close
// child process per request, so closing the viewer cannot leave a resident helper.

struct ParentWatchContext {
    HANDLE parent = nullptr;
    HANDLE stopEvent = nullptr;
};

DWORD WINAPI ParentWatchProc(LPVOID value) {
    auto* context = static_cast<ParentWatchContext*>(value);
    if (!context) return 0;
    HANDLE handles[2]{context->parent, context->stopEvent};
    const DWORD wait = WaitForMultipleObjects(2u, handles, FALSE, INFINITE);
    if (wait == WAIT_OBJECT_0) {
        // The viewer vanished without getting a chance to close its Job handle
        // (crash, forced termination, Job assignment failure). Never leave a
        // vendor RAW codec helper orphaned in that case.
        TerminateProcess(GetCurrentProcess(), ERROR_PROCESS_ABORTED);
    }
    if (context->parent) CloseHandle(context->parent);
    delete context;
    return 0;
}

}  // namespace

bool ExtractEmbeddedRawPreview(
    const std::wstring& sourcePath,
    UINT requestedEdge,
    std::vector<BYTE>& encodedPreview,
    const std::function<bool()>& shouldCancel,
    UINT* actualEdge,
    UINT* containerOrientation) {
    return ExtractEmbeddedJpegToBytes(
        sourcePath, encodedPreview, requestedEdge, shouldCancel, actualEdge, containerOrientation);
}

bool IsRawWorkerInvocation(int argc, wchar_t** argv) {
    if (!argv || argc < 4) return false;
    return wcscmp(argv[1], L"--raw-worker") == 0 ||
        wcscmp(argv[1], L"--raw-worker-draft") == 0 ||
        wcscmp(argv[1], L"--raw-worker-metadata") == 0 ||
        wcscmp(argv[1], L"--raw-worker-full") == 0;
}

int RunRawWorkerInvocation(int argc, wchar_t** argv) {
    if (!IsRawWorkerInvocation(argc, argv)) return 2;
    const bool fullResolution = wcscmp(argv[1], L"--raw-worker-full") == 0;
    const bool colorDraft = wcscmp(argv[1], L"--raw-worker-draft") == 0;
    const bool metadata = wcscmp(argv[1], L"--raw-worker-metadata") == 0;
    const std::wstring source = argv[2];
    const std::wstring output = argv[3];
    const bool allowShell = !fullResolution && argc >= 5 && wcstol(argv[4], nullptr, 10) != 0;
    const UINT edge = !fullResolution && argc >= 6
        ? static_cast<UINT>(std::max<long>(512, wcstol(argv[5], nullptr, 10)))
        : 2048u;
    const DWORD parentPid = (fullResolution || colorDraft || metadata)
        ? (argc >= 5 ? static_cast<DWORD>(wcstoul(argv[4], nullptr, 10)) : 0u)
        : (argc >= 7 ? static_cast<DWORD>(wcstoul(argv[6], nullptr, 10)) : 0u);

    HANDLE parentWatchStop = nullptr;
    HANDLE parentWatchThread = nullptr;
    if (parentPid != 0u) {
        HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
        if (!parent) return 4;
        parentWatchStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!parentWatchStop) {
            CloseHandle(parent);
            return 4;
        }
        auto* context = new (std::nothrow) ParentWatchContext{parent, parentWatchStop};
        if (!context) {
            CloseHandle(parent);
            CloseHandle(parentWatchStop);
            return 4;
        }
        parentWatchThread = CreateThread(nullptr, 0, ParentWatchProc, context, 0, nullptr);
        if (!parentWatchThread) {
            CloseHandle(parent);
            delete context;
            CloseHandle(parentWatchStop);
            return 4;
        }
    }

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    RawWorkerPreviewSource workerPreviewSource = RawWorkerPreviewSource::Unknown;
    UINT workerContainerOrientation = 0u;
    const auto decodeFullRaster = [&]() -> HRESULT {
        const ULONGLONG libRawStarted = GetTickCount64();
        HRESULT hr = DecodeLibRawFullToFile(source, output);
        if (SUCCEEDED(hr)) {
            workerPreviewSource = RawWorkerPreviewSource::LibRawDeveloped;
            workerContainerOrientation = 1u;
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"RAW_FULL",
                L"route=libraw elapsedMs=" +
                    std::to_wstring(GetTickCount64() - libRawStarted) +
                    L" hr=" + std::to_wstring(static_cast<unsigned long>(hr)) +
                    L" path=" + source);
        }
        if (FAILED(hr)) {
            const ULONGLONG wicStarted = GetTickCount64();
            hr = DecodeWicRawFullToFile(source, output);
            if (SUCCEEDED(hr)) {
                workerPreviewSource = RawWorkerPreviewSource::WicRawDeveloped;
                workerContainerOrientation = 1u;
            }
            if (fasticc::VerboseDiagnosticsEnabled()) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"RAW_FULL",
                    L"route=wic-fallback elapsedMs=" +
                        std::to_wstring(GetTickCount64() - wicStarted) +
                        L" hr=" + std::to_wstring(static_cast<unsigned long>(hr)) +
                        L" path=" + source);
            }
        }
        return hr;
    };
    const auto decodeColorDraft = [&]() -> HRESULT {
        const ULONGLONG started = GetTickCount64();
        const HRESULT hr = DecodeLibRawColorDraftToFile(source, output);
        if (SUCCEEDED(hr)) {
            workerPreviewSource = RawWorkerPreviewSource::LibRawDeveloped;
            workerContainerOrientation = 1u;
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"RAW_DRAFT",
                L"route=libraw-half-size elapsedMs=" +
                    std::to_wstring(GetTickCount64() - started) +
                L" hr=" + std::to_wstring(static_cast<unsigned long>(hr)) +
                L" path=" + source);
        }
        return hr;
    };
    bool ok = false;
    HRESULT fullResolutionHr = E_FAIL;
    if (metadata) {
        ok = ReadLibRawShootingMetadataToFile(source, output);
    } else if (fullResolution) {
        // LibRaw ships with Qiewer and is the primary full-resolution RAW path.
        // WIC remains only a secondary fallback for unusual vendor codecs.
        fullResolutionHr = decodeFullRaster();
        ok = SUCCEEDED(fullResolutionHr);
    } else if (colorDraft) {
        // A color draft must be genuine bounded LibRaw processing. Do not use
        // WIC/Shell fallback here because neither is sensor-developed color.
        fullResolutionHr = decodeColorDraft();
        ok = SUCCEEDED(fullResolutionHr);
    } else {
        std::vector<BYTE> embeddedPreview;
        UINT embeddedPreviewEdge = 0u;
        ok = ExtractEmbeddedJpegToBytes(source, embeddedPreview, edge, {}, &embeddedPreviewEdge) &&
            WriteBytes(output, embeddedPreview.data(), embeddedPreview.size());
        if (ok) {
            workerPreviewSource = RawWorkerPreviewSource::EmbeddedJpeg;
            // Hash the already-resident preview bytes directly instead of reading
            // the written file back from disk.
            WritePreviewMetadata(
                output, workerPreviewSource, workerContainerOrientation,
                embeddedPreview.data(), embeddedPreview.size());
        } else {
            // Main-canvas RAW pixels must stay clean. Never fall back to Explorer's
            // thumbnail provider here because Qiewer's shell provider can bake a
            // RAF/CR2/... badge into the HBITMAP. If no usable embedded JPEG exists,
            // develop a clean raster through LibRaw/WIC inside this killable worker.
            fullResolutionHr = decodeFullRaster();
            ok = SUCCEEDED(fullResolutionHr);
            if (ok && workerPreviewSource != RawWorkerPreviewSource::Unknown) {
                std::vector<BYTE> outputBytes;
                if (ReadFileLimited(output, outputBytes)) {
                    WritePreviewMetadata(
                        output, workerPreviewSource, workerContainerOrientation,
                        outputBytes.data(), outputBytes.size());
                }
            }
        }
        (void)allowShell;
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    if (parentWatchStop) SetEvent(parentWatchStop);
    if (parentWatchThread) {
        // The watcher owns the parent handle and reads stopEvent until it
        // returns. Do not close stopEvent while that thread may still be in
        // WaitForMultipleObjects; the stop signal makes this an orderly join.
        WaitForSingleObject(parentWatchThread, INFINITE);
        CloseHandle(parentWatchThread);
    }
    if (parentWatchStop) CloseHandle(parentWatchStop);
    if (ok) return 0;
    if ((fullResolution || colorDraft) && fullResolutionHr == WINCODEC_ERR_COMPONENTNOTFOUND) return 10;
    return 3;
}

static void PersistRawPreviewCacheEntry(
    const std::wstring& persistentCache,
    const RawWorkerResult& result,
    std::uintmax_t maximumCacheBytes) {
    if (persistentCache.empty() || result.encodedPreview.empty()) return;
    WriteBytesAtomic(persistentCache, result.encodedPreview.data(), result.encodedPreview.size());
    if (result.previewSource != RawWorkerPreviewSource::Unknown) {
        WritePreviewMetadata(
            persistentCache, result.previewSource, result.containerOrientation,
            result.encodedPreview.data(), result.encodedPreview.size());
    }
    static std::atomic<unsigned int> trimCounter{0};
    if ((trimCounter.fetch_add(1) & 31u) == 0u) {
        TrimPersistentRawCache(std::max<std::uintmax_t>(64ull * 1024ull * 1024ull, maximumCacheBytes));
    }
}

RawWorkerResult DecodeRawPreviewIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    bool allowShellFallback,
    UINT requestedEdge,
    std::uintmax_t maximumCacheBytes,
    bool backgroundLane,
    const std::function<bool()>& shouldCancel) {
    RawWorkerResult result;
    const ULONGLONG isolatedStarted = GetTickCount64();
    requestedEdge = NormalizeRawPreviewEdge(requestedEdge);
    const std::wstring persistentCache = PersistentPreviewPath(
        sourcePath, requestedEdge, allowShellFallback);
    // v8 and older could persist generic preview-worker failures for ten minutes.
    // Preview exit code 3 does not distinguish unsupported input from a transient
    // process/output failure, so those markers are not authoritative.  Remove
    // them lazily and keep only successful preview bytes as persistent cache.
    const std::wstring legacyPersistentFailure = PersistentFailurePath(persistentCache);
    if (!legacyPersistentFailure.empty()) DeleteFileW(legacyPersistentFailure.c_str());
    if (!persistentCache.empty() && ReadFileLimited(persistentCache, result.encodedPreview)) {
        if (ReadPreviewMetadata(
                persistentCache, result.encodedPreview,
                result.previewSource, result.containerOrientation)) {
            result.result = S_OK;
            result.usedShellFallback = false;
            result.persistentCacheHit = true;
            result.totalElapsedMs = GetTickCount64() - isolatedStarted;
            // Refresh LRU time without rewriting the preview bytes.
            const auto touchFile = [](const std::wstring& filePath) {
                HANDLE handle = CreateFileW(filePath.c_str(), FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle != INVALID_HANDLE_VALUE) {
                    FILETIME now{};
                    GetSystemTimeAsFileTime(&now);
                    SetFileTime(handle, nullptr, nullptr, &now);
                    CloseHandle(handle);
                }
            };
            touchFile(persistentCache);
            touchFile(PreviewMetadataPath(persistentCache));
            return result;
        }
        // Fail-closed: unverified persistent cache entries lacking matching .meta
        // provenance are re-populated once through the isolated worker.
        result.encodedPreview.clear();
    }
    if (shouldCancel && shouldCancel()) {
        result.cancelled = true;
        result.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        return result;
    }

#ifndef QIEWER_MEDIA_WORKER_SERVER
    {
        auto& client = ipc::mediaworker::MediaWorkerClient::Shared();
        const auto mediaStatus = client.DecodeRawPreview(
            sourcePath, timeoutMs, allowShellFallback, requestedEdge,
            backgroundLane, result, shouldCancel);
        if (mediaStatus == ipc::mediaworker::CallStatus::Success && !result.encodedPreview.empty()) {
            PersistRawPreviewCacheEntry(persistentCache, result, maximumCacheBytes);
            result.totalElapsedMs = GetTickCount64() - isolatedStarted;
            return result;
        }
        const bool fallbackToOneShot =
            mediaStatus == ipc::mediaworker::CallStatus::Disabled ||
            (mediaStatus == ipc::mediaworker::CallStatus::WorkerUnavailable &&
             !ipc::mediaworker::MediaWorkerClient::WorkerExecutableAvailable());
        if (!fallbackToOneShot) {
            result.totalElapsedMs = GetTickCount64() - isolatedStarted;
            return result;
        }
        result = {};
    }
#else
    (void)backgroundLane;
#endif

    // Do not keep a RAW worker process resident. Vendor codecs can retain
    // hundreds of megabytes and a blocked provider previously survived behind
    // the closed UI. Cache misses use a kill-on-close one-shot worker below.
    const std::wstring executable = ExecutablePath();
    const std::wstring output = TemporaryPreviewPath();
    if (executable.empty() || output.empty()) {
        result.result = E_FAIL;
        result.failureKind = RawWorkerFailureKind::ProcessFailure;
        return result;
    }

    std::wstring command = QuoteArgument(executable) + L" --raw-worker " +
        QuoteArgument(sourcePath) + L" " + QuoteArgument(output) + L" " +
        (allowShellFallback ? L"1" : L"0") + L" " + std::to_wstring(requestedEdge) +
        L" " + std::to_wstring(GetCurrentProcessId());
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const ULONGLONG createStarted = GetTickCount64();
    const BOOL created = CreateProcessW(
        executable.c_str(),
        mutableCommand.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED,
        nullptr,
        nullptr,
        &startup,
        &process);
    result.processCreateMs = GetTickCount64() - createStarted;
    if (!created) {
        result.result = HRESULT_FROM_WIN32(GetLastError());
        result.failureKind = RawWorkerFailureKind::ProcessFailure;
        result.totalElapsedMs = GetTickCount64() - isolatedStarted;
        return result;
    }

    // A kill-on-close job guarantees that a vendor thumbnail provider cannot
    // outlive the viewer if the parent closes while the child is blocked.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
            JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.BasicLimitInformation.ActiveProcessLimit = 1u;
        // A thumbnail provider that needs half a gigabyte for one viewport proxy
        // is pathological for a viewer. Fail the fallback instead of letting two
        // vendor helpers push the whole desktop into memory pressure.
        limits.ProcessMemoryLimit = static_cast<SIZE_T>(512ull * 1024ull * 1024ull);
        if (!SetInformationJobObject(
                job,
                JobObjectExtendedLimitInformation,
                &limits,
                sizeof(limits)) ||
            !AssignProcessToJobObject(job, process.hProcess)) {
            CloseHandle(job);
            job = nullptr;
        }
    }
    ResumeThread(process.hThread);

    const ULONGLONG started = GetTickCount64();
    DWORD wait = WAIT_TIMEOUT;
    for (;;) {
        wait = WaitForSingleObject(process.hProcess, 50u);
        if (wait == WAIT_OBJECT_0) break;
        if (wait != WAIT_TIMEOUT) break;
        if (shouldCancel && shouldCancel()) {
            result.cancelled = true;
            result.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            if (job) TerminateJobObject(job, ERROR_CANCELLED);
            else TerminateProcess(process.hProcess, ERROR_CANCELLED);
            WaitForSingleObject(process.hProcess, 1000);
            break;
        }
        if (GetTickCount64() - started >= static_cast<ULONGLONG>(std::max(100, timeoutMs))) {
            result.timedOut = true;
            result.result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            if (job) TerminateJobObject(job, ERROR_TIMEOUT);
            else TerminateProcess(process.hProcess, ERROR_TIMEOUT);
            WaitForSingleObject(process.hProcess, 1000);
            break;
        }
    }
    result.workerWaitMs = GetTickCount64() - started;
    if (result.cancelled || result.timedOut) {
        // Result is already set above; cancelled jobs are intentionally not
        // persisted as failures because navigation may return to this file.
    } else if (wait == WAIT_OBJECT_0) {
        DWORD exitCode = 3;
        GetExitCodeProcess(process.hProcess, &exitCode);
        bool outputRead = false;
        if (exitCode == 0u) {
            const ULONGLONG outputReadStarted = GetTickCount64();
            outputRead = ReadFileLimited(output, result.encodedPreview);
            result.outputReadMs = GetTickCount64() - outputReadStarted;
        }
        if (exitCode == 0u && outputRead) {
            result.result = S_OK;
            result.usedShellFallback = false;
            (void)ReadPreviewMetadata(
                output, result.encodedPreview, result.previewSource, result.containerOrientation);
            PersistRawPreviewCacheEntry(persistentCache, result, maximumCacheBytes);
        } else if (exitCode == 10u) {
            result.result = WINCODEC_ERR_COMPONENTNOTFOUND;
            result.failureKind = RawWorkerFailureKind::StableUnsupported;
        } else if (exitCode == 0u) {
            result.result = E_FAIL;
            result.failureKind = RawWorkerFailureKind::OutputFailure;
        } else {
            result.result = E_FAIL;
            result.failureKind = RawWorkerFailureKind::ProcessFailure;
        }
    } else {
        const DWORD error = GetLastError();
        if (job) {
            TerminateJobObject(job, error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
        } else {
            TerminateProcess(process.hProcess, error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
        }
        WaitForSingleObject(process.hProcess, 1000);
        result.result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
        result.failureKind = RawWorkerFailureKind::ProcessFailure;
    }

    if (job) CloseHandle(job);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    DeleteFileW(output.c_str());
    DeleteFileW(PreviewMetadataPath(output).c_str());
    result.totalElapsedMs = GetTickCount64() - isolatedStarted;
    return result;
}

enum class LibRawWorkerRequest { Full, Draft, ShootingMetadata };

RawWorkerResult DecodeRawLibRawIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    LibRawWorkerRequest request,
    const std::function<bool()>& shouldCancel) {
    RawWorkerResult result;
    if (shouldCancel && shouldCancel()) {
        result.cancelled = true;
        result.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        return result;
    }
    const std::wstring executable = ExecutablePath();
    const std::wstring output = TemporaryPreviewPath();
    if (executable.empty() || output.empty()) return result;

    const bool boundedColorDraft = request == LibRawWorkerRequest::Draft;
    const bool metadata = request == LibRawWorkerRequest::ShootingMetadata;
    std::wstring command = QuoteArgument(executable) +
        (metadata ? L" --raw-worker-metadata " :
            boundedColorDraft ? L" --raw-worker-draft " : L" --raw-worker-full ") +
        QuoteArgument(sourcePath) + L" " + QuoteArgument(output) + L" " +
        std::to_wstring(GetCurrentProcessId());
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(
        executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED,
        nullptr, nullptr, &startup, &process);
    if (!created) {
        result.result = HRESULT_FROM_WIN32(GetLastError());
        return result;
    }

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
            JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.BasicLimitInformation.ActiveProcessLimit = 1u;
        // The draft remains a separate bounded child but has a smaller ceiling
        // because LibRaw produces a half-size sensor development. Full RAW
        // retains its existing ceiling and quality path.
        limits.ProcessMemoryLimit = static_cast<SIZE_T>(
            (metadata ? 256ull : boundedColorDraft ? 1024ull : 2048ull) * 1024ull * 1024ull);
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                &limits, sizeof(limits)) ||
            !AssignProcessToJobObject(job, process.hProcess)) {
            CloseHandle(job);
            job = nullptr;
        }
    }
    ResumeThread(process.hThread);

    const ULONGLONG started = GetTickCount64();
    DWORD wait = WAIT_TIMEOUT;
    const int boundedTimeout = std::max(1000, timeoutMs);
    for (;;) {
        wait = WaitForSingleObject(process.hProcess, 50u);
        if (wait == WAIT_OBJECT_0 || wait != WAIT_TIMEOUT) break;
        if (shouldCancel && shouldCancel()) {
            result.cancelled = true;
            result.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            if (job) TerminateJobObject(job, ERROR_CANCELLED);
            else TerminateProcess(process.hProcess, ERROR_CANCELLED);
            WaitForSingleObject(process.hProcess, 1000u);
            break;
        }
        if (GetTickCount64() - started >= static_cast<ULONGLONG>(boundedTimeout)) {
            result.timedOut = true;
            result.result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            if (job) TerminateJobObject(job, ERROR_TIMEOUT);
            else TerminateProcess(process.hProcess, ERROR_TIMEOUT);
            WaitForSingleObject(process.hProcess, 1000u);
            break;
        }
    }

    if (!result.cancelled && !result.timedOut && wait == WAIT_OBJECT_0) {
        DWORD exitCode = 3u;
        GetExitCodeProcess(process.hProcess, &exitCode);
        const std::uintmax_t maximumOutputBytes = metadata ? kMaximumShootingMetadataBytes :
            boundedColorDraft ? kMaximumPreviewBytes : kMaximumFullRawBytes;
        if (exitCode == 0u && ReadFileLimited(output, result.encodedPreview, maximumOutputBytes)) {
            result.result = S_OK;
        } else if (exitCode == 10u) {
            result.result = WINCODEC_ERR_COMPONENTNOTFOUND;
        } else {
            // Do not poison the per-file codec-unavailable cache for transient
            // child failures, output-cap failures, codec crashes, or OOM.
            result.result = E_FAIL;
        }
    } else if (!result.cancelled && !result.timedOut && wait != WAIT_OBJECT_0) {
        const DWORD error = GetLastError();
        result.result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
    }

    if (job) CloseHandle(job);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    DeleteFileW(output.c_str());
    const std::wstring metaPath = PreviewMetadataPath(output);
    if (!metaPath.empty()) DeleteFileW(metaPath.c_str());
    return result;
}

RawWorkerResult DecodeRawColorDraftIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    const std::function<bool()>& shouldCancel) {
#ifndef QIEWER_MEDIA_WORKER_SERVER
    {
        RawWorkerResult result;
        const auto mediaStatus = ipc::mediaworker::MediaWorkerClient::Shared().DecodeRawColorDraft(
            sourcePath, timeoutMs, result, shouldCancel);
        const bool fallbackToOneShot =
            mediaStatus == ipc::mediaworker::CallStatus::Disabled ||
            (mediaStatus == ipc::mediaworker::CallStatus::WorkerUnavailable &&
             !ipc::mediaworker::MediaWorkerClient::WorkerExecutableAvailable());
        if (!fallbackToOneShot) return result;
    }
#endif
    return DecodeRawLibRawIsolated(sourcePath, timeoutMs, LibRawWorkerRequest::Draft, shouldCancel);
}

RawWorkerResult DecodeRawFullIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    const std::function<bool()>& shouldCancel) {
#ifndef QIEWER_MEDIA_WORKER_SERVER
    {
        RawWorkerResult result;
        const auto mediaStatus = ipc::mediaworker::MediaWorkerClient::Shared().DecodeRawFull(
            sourcePath, timeoutMs, result, shouldCancel);
        const bool fallbackToOneShot =
            mediaStatus == ipc::mediaworker::CallStatus::Disabled ||
            (mediaStatus == ipc::mediaworker::CallStatus::WorkerUnavailable &&
             !ipc::mediaworker::MediaWorkerClient::WorkerExecutableAvailable());
        if (!fallbackToOneShot) return result;
    }
#endif
    return DecodeRawLibRawIsolated(sourcePath, timeoutMs, LibRawWorkerRequest::Full, shouldCancel);
}

std::wstring ReadRawShootingMetadataIsolated(
    const std::wstring& sourcePath, const std::function<bool()>& shouldCancel,
    qiewer::raw::RawOrientedDimensions* dimensions) {
    if (dimensions) *dimensions={};
    const auto clean=[&](std::wstring text) {
        const auto geometry=qiewer::raw::TakeRawDimensionsTrailer(text);
        if(dimensions) *dimensions=geometry;
        return text;
    };
#ifndef QIEWER_MEDIA_WORKER_SERVER
    {
        std::wstring metadata;
        const auto mediaStatus = ipc::mediaworker::MediaWorkerClient::Shared().ReadRawShootingMetadata(
            sourcePath, 4000, metadata, shouldCancel);
        const bool fallbackToOneShot =
            mediaStatus == ipc::mediaworker::CallStatus::Disabled ||
            (mediaStatus == ipc::mediaworker::CallStatus::WorkerUnavailable &&
             !ipc::mediaworker::MediaWorkerClient::WorkerExecutableAvailable());
        if (!fallbackToOneShot) return clean(std::move(metadata));
    }
#endif
    const auto result = DecodeRawLibRawIsolated(
        sourcePath, 4000, LibRawWorkerRequest::ShootingMetadata, shouldCancel);
    const auto& bytes = result.encodedPreview;
    if (FAILED(result.result) || bytes.empty() || bytes.size() % sizeof(wchar_t) != 0u) return {};
    std::wstring text(bytes.size() / sizeof(wchar_t), L'\0');
    std::memcpy(text.data(), bytes.data(), bytes.size());
    return clean(std::move(text));
}

bool ClearRawPreviewCache() {
    const std::wstring localAppData = LocalAppDataFolder();
    if (localAppData.empty()) return false;
    bool ok = true;
    for (const wchar_t* appFolder : {L"Qiewer", L"FastICCView"}) {
        const std::filesystem::path folder =
            std::filesystem::path(localAppData) / appFolder / L"RawCache";
        std::error_code error;
        if (!std::filesystem::exists(folder, error)) {
            if (error) ok = false;
            continue;
        }
        error.clear();
        std::filesystem::remove_all(folder, error);
        if (error) ok = false;
    }
    return ok;
}

namespace raw_worker_ops {

HRESULT DecodeRawPreviewInMemory(
    const std::wstring& sourcePath,
    bool allowShellFallback,
    UINT requestedEdge,
    std::vector<BYTE>& outBytes,
    RawWorkerPreviewSource& outSource,
    UINT& outContainerOrientation,
    RawWorkerFailureKind& outFailureKind) {
    (void)allowShellFallback;
    outBytes.clear();
    outSource = RawWorkerPreviewSource::Unknown;
    outContainerOrientation = 0u;
    outFailureKind = RawWorkerFailureKind::None;
    const UINT edge = NormalizeRawPreviewEdge(requestedEdge);
    UINT embeddedEdge = 0u;
    if (ExtractEmbeddedJpegToBytes(sourcePath, outBytes, edge, {}, &embeddedEdge, &outContainerOrientation) &&
        !outBytes.empty()) {
        outSource = RawWorkerPreviewSource::EmbeddedJpeg;
        return S_OK;
    }
    return DecodeRawFullInMemory(sourcePath, false, outBytes, outSource, outFailureKind);
}

HRESULT DecodeRawFullInMemory(
    const std::wstring& sourcePath,
    bool colorDraft,
    std::vector<BYTE>& outBytes,
    RawWorkerPreviewSource& outSource,
    RawWorkerFailureKind& outFailureKind) {
    outBytes.clear();
    outSource = RawWorkerPreviewSource::Unknown;
    outFailureKind = RawWorkerFailureKind::None;
    const LibRawRenderProfile profile =
        colorDraft ? LibRawRenderProfile::BoundedColorDraft : LibRawRenderProfile::Full;
    HRESULT hr = DecodeLibRawInternal(sourcePath, {}, profile, &outBytes);
    if (SUCCEEDED(hr) && !outBytes.empty()) {
        outSource = RawWorkerPreviewSource::LibRawDeveloped;
        return S_OK;
    }
    outBytes.clear();
    if (!colorDraft) {
        hr = DecodeWicRawFullInternal(sourcePath, {}, &outBytes);
        if (SUCCEEDED(hr) && !outBytes.empty()) {
            outSource = RawWorkerPreviewSource::WicRawDeveloped;
            return S_OK;
        }
        outBytes.clear();
    }
    outFailureKind = hr == WINCODEC_ERR_COMPONENTNOTFOUND
        ? RawWorkerFailureKind::StableUnsupported
        : RawWorkerFailureKind::OutputFailure;
    return FAILED(hr) ? hr : E_FAIL;
}

bool ReadRawShootingMetadataInMemory(
    const std::wstring& sourcePath,
    std::vector<BYTE>& outBytes) {
    return FormatLibRawShootingMetadataBytes(sourcePath, outBytes);
}

}  // namespace raw_worker_ops

}  // namespace fasticc
