#include "file_identity.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>

namespace fasticc {

namespace {

} // namespace

std::wstring NormalizeFallbackPath(const std::wstring& path) noexcept {
    if (path.empty()) return {};
    try {
        std::wstring normalized = std::filesystem::weakly_canonical(
            std::filesystem::path(path)).wstring();
        std::transform(normalized.begin(), normalized.end(), normalized.begin(),
            [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
        return normalized;
    } catch (...) {
        try {
            std::wstring normalized = std::filesystem::absolute(
                std::filesystem::path(path)).lexically_normal().wstring();
            std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
            return normalized;
        } catch (...) {
            std::wstring normalized = path;
            std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
            return normalized;
        }
    }
}

namespace {

bool SameFallbackPath(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept {
    return !left.normalizedPath.empty() && left.normalizedPath == right.normalizedPath;
}

FileIdentityRecord QueryAttributeFallback(const std::wstring& path) noexcept {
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
    record.normalizedPath = NormalizeFallbackPath(path);
    record.valid = true;
    return record;
}

} // namespace

FileIdentityRecord QueryFileIdentity(
    const std::wstring& path,
    bool allowAttributeFallback,
    const LogicalPathKey* knownLogicalKey) noexcept {
    FileIdentityRecord record;
    const auto lexical = (knownLogicalKey && !knownLogicalKey->empty())
        ? *knownLogicalKey
        : MakeLogicalPathKey(path, FullPath(L"."));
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
            record.volumeSerialNumber = info.dwVolumeSerialNumber;
            record.fileIndex =
                (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32u) |
                static_cast<std::uint64_t>(info.nFileIndexLow);
            record.hasStableFileId = record.fileIndex != 0u;
            if (record.hasStableFileId) {
                record.normalizedPath = ToLower(openPath);
            } else {
                record.normalizedPath = NormalizeFallbackPath(openPath);
            }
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
            record.logicalPathKey = (knownLogicalKey && !knownLogicalKey->empty())
                ? *knownLogicalKey
                : MakeLogicalPathKey(openPath, L"", QueryFolderPathCasePolicy(std::filesystem::path(openPath).parent_path().wstring()));
            return record;
        }
    }
    if (allowAttributeFallback) {
        record = QueryAttributeFallback(openPath);
        if (record.valid) {
            record.logicalPathKey = (knownLogicalKey && !knownLogicalKey->empty())
                ? *knownLogicalKey
                : MakeLogicalPathKey(openPath, L"", QueryFolderPathCasePolicy(std::filesystem::path(openPath).parent_path().wstring()));
        }
    }
    return record;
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
