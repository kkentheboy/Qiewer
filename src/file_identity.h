#pragma once
#include "path_utils.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdint>
struct FILETIME { std::uint32_t dwLowDateTime = 0u; std::uint32_t dwHighDateTime = 0u; };
using DWORD = std::uint32_t;
#endif

#include <cstdint>
#include <string>

namespace fasticc {

enum class FileIdentityQuerySite : std::uint8_t {
    Other = 0,
    Ui,
    DecodeBefore,
    DecodeAfter,
    WriteBoundary,
    Background,
    Count
};

struct FileIdentityRecord {
    // Derived ingest metadata, independent of the physical identity below.
    LogicalPathKey logicalPathKey;
    std::uint64_t fileSize = 0u;
    FILETIME lastWrite{};
    FILETIME creationTime{};
    DWORD volumeSerialNumber = 0u;
    std::uint64_t fileIndex = 0u;
    std::int64_t changeTime = 0;
    // Populated when the filesystem cannot provide a stable file id. It is
    // part of the fallback identity together with size and last-write time.
    std::wstring normalizedPath;
    // Attribute-fallback records keep their canonical path here. Stable-ID
    // records keep a cheap lexical path for compatibility; expensive
    // canonicalization is never needed for mixed stable/fallback comparison
    // when the captured logical key is available.
    bool normalizedPathCanonical = false;
    bool hasStableFileId = false;
    bool hasChangeTime = false;
    bool valid = false;
};

// Reads the strongest identity Windows exposes for a regular file. When
// allowAttributeFallback is true, virtual/network filesystems that reject a
// handle query fall back to size + last-write time rather than becoming
// permanently uncacheable.
FileIdentityRecord QueryFileIdentity(
    const std::wstring& path,
    bool allowAttributeFallback = true,
    const LogicalPathKey* knownLogicalKey = nullptr) noexcept;

FileIdentityRecord QueryFileIdentity(
    const std::wstring& path,
    FileIdentityQuerySite site,
    bool allowAttributeFallback = true,
    const LogicalPathKey* knownLogicalKey = nullptr) noexcept;

// Normalize a fallback path with the case policy captured by background
// ingest. Unknown and Sensitive deliberately preserve component case; only an
// explicitly Insensitive policy folds it. The one-argument form is
// conservative and uses Unknown when no captured policy is available.
std::wstring NormalizeFallbackPath(
    const std::wstring& path,
    PathCasePolicy casePolicy) noexcept;
std::wstring NormalizeFallbackPath(const std::wstring& path) noexcept;
#ifdef _WIN32
// Strong identity of an already-owned file object. Never reopens a path or
// falls back to path attributes after a publication/cleanup race.
FileIdentityRecord QueryFileHandleIdentity(HANDLE file) noexcept;
#endif
// Lightweight production evidence collected only when QIEWER_VERBOSE_DIAGNOSTICS
// is enabled. Kept inside file_identity so low-level tests do not acquire a
// dependency on the application performance-metrics module.
std::wstring FormatFileIdentityPerformanceSummary() noexcept;

bool SameFileIdentity(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept;

// Hard-link creation can change NTFS ChangeTime without changing the file
// represented by a snapshot. Use only for that narrow transition check.
bool SameFileIdentityIgnoringChangeTime(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept;

bool SameStableFileObject(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept;

bool MatchesStableFileIdentity(
    const FileIdentityRecord& expected,
    const FileIdentityRecord& actual) noexcept;

std::string FileIdentityFingerprintString(const FileIdentityRecord& identity);

} // namespace fasticc
