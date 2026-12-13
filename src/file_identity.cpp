#include "test_hooks.h"
#include "file_identity.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <iomanip>
#include <sstream>
#include <cwctype>
#include <filesystem>

namespace fasticc {

namespace {

struct IdentityPerfCounters {
    std::atomic<std::uint64_t> queryCount{0u};
    std::atomic<std::uint64_t> queryKnownKeyCount{0u};
    std::atomic<std::uint64_t> queryTicks{0u};
    std::atomic<std::uint64_t> queryMaxTicks{0u};
    std::atomic<std::uint64_t> fallbackCount{0u};
    std::atomic<std::uint64_t> fallbackTicks{0u};
    std::atomic<std::uint64_t> fallbackMaxTicks{0u};
    std::array<std::atomic<std::uint64_t>,
        static_cast<std::size_t>(FileIdentityQuerySite::Count)> siteCount{};
    std::array<std::atomic<std::uint64_t>,
        static_cast<std::size_t>(FileIdentityQuerySite::Count)> siteTicks{};
    std::array<std::atomic<std::uint64_t>,
        static_cast<std::size_t>(FileIdentityQuerySite::Count)> siteMaxTicks{};

    IdentityPerfCounters() noexcept {
        for (auto& value : siteCount) value.store(0u, std::memory_order_relaxed);
        for (auto& value : siteTicks) value.store(0u, std::memory_order_relaxed);
        for (auto& value : siteMaxTicks) value.store(0u, std::memory_order_relaxed);
    }
};

IdentityPerfCounters& IdentityPerf() noexcept {
    static IdentityPerfCounters counters;
    return counters;
}

bool IdentityPerfEnabled() noexcept {
    static const bool enabled = []() noexcept {
        wchar_t value[8]{};
        const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
            L"QIEWER_VERBOSE_DIAGNOSTICS", value, static_cast<DWORD>(sizeof(value) / sizeof(value[0])));
        return length > 0u && value[0] != L'0';
    }();
    return enabled;
}

std::uint64_t IdentityPerfTick() noexcept {
    LARGE_INTEGER value{};
    return QueryPerformanceCounter(&value) && value.QuadPart > 0
        ? static_cast<std::uint64_t>(value.QuadPart) : 0u;
}

double IdentityPerfMilliseconds(std::uint64_t ticks) noexcept {
    static const double frequency = []() noexcept {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) && value.QuadPart > 0
            ? static_cast<double>(value.QuadPart) : 1.0;
    }();
    return static_cast<double>(ticks) * 1000.0 / frequency;
}

void RecordIdentityElapsed(
    std::atomic<std::uint64_t>& count,
    std::atomic<std::uint64_t>& total,
    std::atomic<std::uint64_t>& maximum,
    std::uint64_t elapsed) noexcept {
    count.fetch_add(1u, std::memory_order_relaxed);
    total.fetch_add(elapsed, std::memory_order_relaxed);
    std::uint64_t observed = maximum.load(std::memory_order_relaxed);
    while (observed < elapsed &&
           !maximum.compare_exchange_weak(observed, elapsed, std::memory_order_relaxed)) {}
}

void RecordIdentityTicks(
    std::atomic<std::uint64_t>& count,
    std::atomic<std::uint64_t>& total,
    std::atomic<std::uint64_t>& maximum,
    std::uint64_t started) noexcept {
    if (started == 0u) return;
    const std::uint64_t ended = IdentityPerfTick();
    if (ended < started) return;
    RecordIdentityElapsed(count, total, maximum, ended - started);
}

} // namespace

std::wstring NormalizeFallbackPath(
    const std::wstring& path,
    PathCasePolicy casePolicy) noexcept {
    const std::uint64_t perfStarted = IdentityPerfEnabled() ? IdentityPerfTick() : 0u;
    struct FallbackPerfScope {
        std::uint64_t started = 0u;
        ~FallbackPerfScope() {
            auto& counters = IdentityPerf();
            RecordIdentityTicks(
                counters.fallbackCount, counters.fallbackTicks, counters.fallbackMaxTicks, started);
        }
    } perfScope{perfStarted};
    if (path.empty()) return {};
    try {
        std::wstring normalized = std::filesystem::weakly_canonical(
            std::filesystem::path(path)).wstring();
        const auto key = MakeLogicalPathKey(normalized, L"", casePolicy);
        return key.empty() ? normalized : key.Value();
    } catch (...) {
        try {
            std::wstring normalized = std::filesystem::absolute(
                std::filesystem::path(path)).lexically_normal().wstring();
            const auto key = MakeLogicalPathKey(normalized, L"", casePolicy);
            return key.empty() ? normalized : key.Value();
        } catch (...) {
            try {
                const auto key = MakeLogicalPathKey(path, L"", casePolicy);
                return key.empty() ? path : key.Value();
            } catch (...) {
                return path;
            }
        }
    }
}

std::wstring NormalizeFallbackPath(const std::wstring& path) noexcept {
    return NormalizeFallbackPath(path, PathCasePolicy::Unknown);
}

namespace {

std::wstring FallbackComparisonPath(
    const FileIdentityRecord& identity,
    PathCasePolicy casePolicy) noexcept {
    try {
        if (!identity.logicalPathKey.empty()) {
            return casePolicy == PathCasePolicy::Insensitive
                ? identity.logicalPathKey.Value() : identity.logicalPathKey.DisplayPath();
        }
        if (identity.normalizedPath.empty()) return {};
        if (casePolicy == PathCasePolicy::Insensitive) {
            const auto key = MakeLogicalPathKey(
                identity.normalizedPath, L"", PathCasePolicy::Insensitive);
            return key.empty() ? identity.normalizedPath : key.Value();
        }
        return identity.normalizedPath;
    } catch (...) {
        return {};
    }
}

bool SameFallbackPath(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept {
    try {
        const bool leftHasKey = !left.logicalPathKey.empty();
        const bool rightHasKey = !right.logicalPathKey.empty();
        if (leftHasKey && rightHasKey) {
            if (left.logicalPathKey.CasePolicy() != right.logicalPathKey.CasePolicy()) return false;
            // An insensitive key is authoritative only when both snapshots were
            // captured under the same insensitive directory policy. Sensitive or
            // unknown policy remains exact and must never alias by case folding.
            const PathCasePolicy casePolicy =
                left.logicalPathKey.CasePolicy() == PathCasePolicy::Insensitive &&
                        right.logicalPathKey.CasePolicy() == PathCasePolicy::Insensitive
                    ? PathCasePolicy::Insensitive : PathCasePolicy::Unknown;
            const std::wstring leftPath = FallbackComparisonPath(left, casePolicy);
            const std::wstring rightPath = FallbackComparisonPath(right, casePolicy);
            return !leftPath.empty() && leftPath == rightPath;
        }
        // A legacy/unknown snapshot cannot borrow another snapshot's proof of
        // insensitive semantics. Compare its retained spelling exactly.
        const PathCasePolicy casePolicy = PathCasePolicy::Unknown;
        const std::wstring leftPath = FallbackComparisonPath(left, casePolicy);
        const std::wstring rightPath = FallbackComparisonPath(right, casePolicy);
        return !leftPath.empty() && leftPath == rightPath;
    } catch (...) {
        return false;
    }
}

LogicalPathKey CaptureLogicalPathKey(
    const std::wstring& path,
    const LogicalPathKey* knownLogicalKey) noexcept {
    if (knownLogicalKey && !knownLogicalKey->empty()) return *knownLogicalKey;
    try {
        const auto parent = std::filesystem::path(path).parent_path().wstring();
        return MakeLogicalPathKey(path, L"", QueryFolderPathCasePolicy(parent));
    } catch (...) {
        return {};
    }
}

FileIdentityRecord QueryAttributeFallback(
    const std::wstring& path,
    const LogicalPathKey& logicalPathKey) noexcept {
    FileIdentityRecord record;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
        return record;
    }
    ULARGE_INTEGER size{};
    size.HighPart = data.nFileSizeHigh;
    size.LowPart = data.nFileSizeLow;
    record.fileSize = size.QuadPart;
    record.lastWrite = data.ftLastWriteTime;
    record.creationTime = data.ftCreationTime;
    record.normalizedPath = NormalizeFallbackPath(
        path, logicalPathKey.empty() ? PathCasePolicy::Unknown : logicalPathKey.CasePolicy());
    record.normalizedPathCanonical = true;
    record.valid = true;
    return record;
}

} // namespace

FileIdentityRecord QueryFileIdentity(
    const std::wstring& path,
    bool allowAttributeFallback,
    const LogicalPathKey* knownLogicalKey) noexcept {
    return QueryFileIdentity(
        path, FileIdentityQuerySite::Other, allowAttributeFallback, knownLogicalKey);
}

FileIdentityRecord QueryFileIdentity(
    const std::wstring& path,
    FileIdentityQuerySite site,
    bool allowAttributeFallback,
    const LogicalPathKey* knownLogicalKey) noexcept {
    const std::uint64_t perfStarted = IdentityPerfEnabled() ? IdentityPerfTick() : 0u;
    struct QueryPerfScope {
        std::uint64_t started = 0u;
        bool knownKey = false;
        FileIdentityQuerySite site = FileIdentityQuerySite::Other;
        ~QueryPerfScope() {
            if (started == 0u) return;
            const std::uint64_t ended = IdentityPerfTick();
            if (ended < started) return;
            const std::uint64_t elapsed = ended - started;
            auto& counters = IdentityPerf();
            RecordIdentityElapsed(
                counters.queryCount, counters.queryTicks, counters.queryMaxTicks, elapsed);
            if (knownKey)
                counters.queryKnownKeyCount.fetch_add(1u, std::memory_order_relaxed);
            const std::size_t index = static_cast<std::size_t>(site);
            if (index >= counters.siteCount.size()) return;
            RecordIdentityElapsed(
                counters.siteCount[index], counters.siteTicks[index],
                counters.siteMaxTicks[index], elapsed);
        }
    } perfScope{perfStarted, knownLogicalKey && !knownLogicalKey->empty(), site};
    FileIdentityRecord record;
    const auto lexical = (knownLogicalKey && !knownLogicalKey->empty())
        ? *knownLogicalKey : MakeLogicalPathKey(path, FullPath(L"."));
    const std::wstring openPath = lexical.empty() ? path : lexical.DisplayPath();
    HANDLE file = CreateFileW(
        openPath.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileInformationByHandle(file, &info) &&
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
            ULARGE_INTEGER size{};
            size.HighPart = info.nFileSizeHigh;
            size.LowPart = info.nFileSizeLow;
            record.fileSize = size.QuadPart;
            record.lastWrite = info.ftLastWriteTime;
            record.creationTime = info.ftCreationTime;
            record.volumeSerialNumber = info.dwVolumeSerialNumber;
            record.fileIndex =
                (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32u) |
                static_cast<std::uint64_t>(info.nFileIndexLow);
            record.hasStableFileId = record.fileIndex != 0u;
            FILE_BASIC_INFO basic{};
            if (GetFileInformationByHandleEx(
                    file, FileBasicInfo, &basic, static_cast<DWORD>(sizeof(basic)))) {
                record.changeTime = basic.ChangeTime.QuadPart;
                record.hasChangeTime = true;
            }
            record.valid = true;
        }
        CloseHandle(file);
        if (record.valid) {
            record.logicalPathKey = CaptureLogicalPathKey(openPath, knownLogicalKey);
            const PathCasePolicy casePolicy = record.logicalPathKey.empty()
                ? PathCasePolicy::Unknown : record.logicalPathKey.CasePolicy();
            if (record.hasStableFileId) {
                // Preserve a non-empty cheap lexical field without applying a
                // process-locale case fold. The captured logical key carries
                // the only authoritative case policy for mixed comparison.
                record.normalizedPath = record.logicalPathKey.empty()
                    ? openPath : record.logicalPathKey.DisplayPath();
                record.normalizedPathCanonical = false;
            } else {
                record.normalizedPath = NormalizeFallbackPath(openPath, casePolicy);
                record.normalizedPathCanonical = true;
            }
            return record;
        }
    }
    if (allowAttributeFallback) {
        const auto logicalPathKey = CaptureLogicalPathKey(openPath, knownLogicalKey);
        record = QueryAttributeFallback(openPath, logicalPathKey);
        if (record.valid) record.logicalPathKey = logicalPathKey;
    }
    return record;
}

FileIdentityRecord QueryFileHandleIdentity(HANDLE file) noexcept {
    FileIdentityRecord record;
    BY_HANDLE_FILE_INFORMATION info{};
    if (file == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return record;
    record.fileIndex = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32u) | info.nFileIndexLow;
    if (!record.fileIndex) return record;
    record.fileSize = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32u) | info.nFileSizeLow;
    record.lastWrite = info.ftLastWriteTime;
    record.creationTime = info.ftCreationTime;
    record.volumeSerialNumber = info.dwVolumeSerialNumber;
    record.hasStableFileId = true;
    FILE_BASIC_INFO basic{};
    if (GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic))) {
        record.changeTime = basic.ChangeTime.QuadPart;
        record.hasChangeTime = true;
    }
    record.valid = true;
    return record;
}

std::wstring FormatFileIdentityPerformanceSummary() noexcept {
    try {
        const auto& counters = IdentityPerf();
        const std::uint64_t queryCount = counters.queryCount.load(std::memory_order_relaxed);
        const std::uint64_t queryTicks = counters.queryTicks.load(std::memory_order_relaxed);
        const std::uint64_t fallbackCount = counters.fallbackCount.load(std::memory_order_relaxed);
        const std::uint64_t fallbackTicks = counters.fallbackTicks.load(std::memory_order_relaxed);
        const auto siteText = [&](FileIdentityQuerySite site) {
            const std::size_t index = static_cast<std::size_t>(site);
            const std::uint64_t count = counters.siteCount[index].load(std::memory_order_relaxed);
            const std::uint64_t ticks = counters.siteTicks[index].load(std::memory_order_relaxed);
            wchar_t text[160]{};
            swprintf_s(
                text, L"count=%llu,total_ms=%.3f,max_ms=%.3f",
                static_cast<unsigned long long>(count),
                IdentityPerfMilliseconds(ticks),
                IdentityPerfMilliseconds(counters.siteMaxTicks[index].load(std::memory_order_relaxed)));
            return std::wstring(text);
        };
        return L"file_identity_query{count=" + std::to_wstring(queryCount) +
            L",known_key=" + std::to_wstring(
                counters.queryKnownKeyCount.load(std::memory_order_relaxed)) +
            L",total_ms=" + std::to_wstring(IdentityPerfMilliseconds(queryTicks)) +
            L",max_ms=" + std::to_wstring(
                IdentityPerfMilliseconds(counters.queryMaxTicks.load(std::memory_order_relaxed))) +
            L"} ui{" + siteText(FileIdentityQuerySite::Ui) +
            L"} decode_before{" + siteText(FileIdentityQuerySite::DecodeBefore) +
            L"} decode_after{" + siteText(FileIdentityQuerySite::DecodeAfter) +
            L"} write{" + siteText(FileIdentityQuerySite::WriteBoundary) +
            L"} background{" + siteText(FileIdentityQuerySite::Background) +
            L"} other{" + siteText(FileIdentityQuerySite::Other) +
            L"} fallback_normalize{count=" + std::to_wstring(fallbackCount) +
            L",total_ms=" + std::to_wstring(IdentityPerfMilliseconds(fallbackTicks)) +
            L",max_ms=" + std::to_wstring(
                IdentityPerfMilliseconds(counters.fallbackMaxTicks.load(std::memory_order_relaxed))) +
            L"}";
    } catch (...) {
        return {};
    }
}

bool SameFileIdentity(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept {
    if (!left.valid || !right.valid || left.fileSize != right.fileSize ||
        CompareFileTime(&left.lastWrite, &right.lastWrite) != 0) {
        return false;
    }
    if (left.hasStableFileId && right.hasStableFileId &&
        (left.volumeSerialNumber != right.volumeSerialNumber ||
         left.fileIndex != right.fileIndex)) {
        return false;
    }
    if (!(left.hasStableFileId && right.hasStableFileId) && !SameFallbackPath(left, right)) {
        return false;
    }
    return !(left.hasChangeTime && right.hasChangeTime && left.changeTime != right.changeTime);
}

bool SameFileIdentityIgnoringChangeTime(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept {
    if (!left.valid || !right.valid || left.fileSize != right.fileSize ||
        CompareFileTime(&left.lastWrite, &right.lastWrite) != 0) {
        return false;
    }
    return !(left.hasStableFileId && right.hasStableFileId &&
        (left.volumeSerialNumber != right.volumeSerialNumber ||
         left.fileIndex != right.fileIndex)) &&
        ((left.hasStableFileId && right.hasStableFileId) || SameFallbackPath(left, right));
}

bool SameStableFileObject(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept {
    return left.valid && right.valid && left.hasStableFileId && right.hasStableFileId &&
        left.volumeSerialNumber == right.volumeSerialNumber &&
        left.fileIndex == right.fileIndex;
}

bool MatchesStableFileIdentity(
    const FileIdentityRecord& expected,
    const FileIdentityRecord& actual) noexcept {
    return SameStableFileObject(expected, actual) && SameFileIdentity(expected, actual);
}

std::string FileIdentityFingerprintString(const FileIdentityRecord& identity) {
    if (!identity.valid) return {};
    if (!identity.hasStableFileId) {
        std::string utf8;
        if (!identity.normalizedPath.empty()) {
            const int size = WideCharToMultiByte(
                CP_UTF8, WC_ERR_INVALID_CHARS, identity.normalizedPath.c_str(),
                static_cast<int>(identity.normalizedPath.size()), nullptr, 0, nullptr, nullptr);
            if (size > 0) {
                utf8.resize(static_cast<std::size_t>(size));
                WideCharToMultiByte(
                    CP_UTF8, WC_ERR_INVALID_CHARS, identity.normalizedPath.c_str(),
                    static_cast<int>(identity.normalizedPath.size()), utf8.data(), size,
                    nullptr, nullptr);
            }
        }
        return "path:" + utf8 + ":" + std::to_string(identity.fileSize) + ":" +
            std::to_string(identity.lastWrite.dwHighDateTime) + ":" +
            std::to_string(identity.lastWrite.dwLowDateTime);
    }
    const std::uint32_t indexHigh = static_cast<std::uint32_t>(identity.fileIndex >> 32u);
    const std::uint32_t indexLow = static_cast<std::uint32_t>(identity.fileIndex & 0xffffffffu);
    const std::uint32_t sizeHigh = static_cast<std::uint32_t>(identity.fileSize >> 32u);
    const std::uint32_t sizeLow = static_cast<std::uint32_t>(identity.fileSize & 0xffffffffu);
    return std::to_string(identity.volumeSerialNumber) + ":" +
        std::to_string(indexHigh) + ":" + std::to_string(indexLow) + ":" +
        std::to_string(sizeHigh) + ":" + std::to_string(sizeLow) + ":" +
        std::to_string(identity.lastWrite.dwHighDateTime) + ":" +
        std::to_string(identity.lastWrite.dwLowDateTime);
}

} // namespace fasticc
