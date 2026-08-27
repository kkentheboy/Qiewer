#include "file_identity.h"

namespace fasticc {

namespace {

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
    record.valid = true;
    return record;
}

} // namespace

FileIdentityRecord QueryFileIdentity(
    const std::wstring& path,
    bool allowAttributeFallback) noexcept {
    FileIdentityRecord record;
    HANDLE file = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES,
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
            FILE_BASIC_INFO basic{};
            if (GetFileInformationByHandleEx(
                    file, FileBasicInfo, &basic, static_cast<DWORD>(sizeof(basic)))) {
                record.changeTime = basic.ChangeTime.QuadPart;
                record.hasChangeTime = true;
            }
            record.valid = true;
        }
        CloseHandle(file);
        if (record.valid) return record;
    }
    return allowAttributeFallback ? QueryAttributeFallback(path) : FileIdentityRecord{};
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
         left.fileIndex != right.fileIndex));
}

std::string FileIdentityFingerprintString(const FileIdentityRecord& identity) {
    if (!identity.valid) return {};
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
