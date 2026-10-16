#include "atomic_file_writer.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <utility>

namespace fasticc {

namespace {

std::wstring MakeAtomicTemporaryPath(const std::wstring& path) {
    static std::atomic<std::uint64_t> sequence{0u};
    return path + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetCurrentThreadId()) + L"." + std::to_wstring(GetTickCount64()) + L"." +
        std::to_wstring(sequence.fetch_add(1u, std::memory_order_relaxed));
}

bool MarkHandleForDeletion(HANDLE file) noexcept {
    if (file == INVALID_HANDLE_VALUE) return false;
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    return SetFileInformationByHandle(
        file, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
}

bool WriteBytesToHandle(
    HANDLE file,
    const void* data,
    std::size_t size) noexcept {
    if (file == INVALID_HANDLE_VALUE || (!data && size != 0u)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::size_t offset = 0u;
    while (offset < size) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(
            size - offset, 16u * 1024u * 1024u));
        DWORD written = 0u;
        if (!WriteFile(file, bytes + offset, chunk, &written, nullptr)) {
            return false;
        }
        if (written != chunk) {
            SetLastError(ERROR_WRITE_FAULT);
            return false;
        }
        offset += written;
    }
    return true;
}

bool SameStableFileObject(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept {
    return left.valid && right.valid && left.hasStableFileId && right.hasStableFileId &&
        left.volumeSerialNumber == right.volumeSerialNumber &&
        left.fileIndex == right.fileIndex;
}

} // namespace

OwnedTemporaryFile::~OwnedTemporaryFile() noexcept {
    if (handle_ == INVALID_HANDLE_VALUE) return;
    if (!published_) {
        (void)Abandon();
    } else {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
}

OwnedTemporaryFile::OwnedTemporaryFile(OwnedTemporaryFile&& other) noexcept
    : handle_(other.handle_),
      path_(std::move(other.path_)),
      createdIdentity_(other.createdIdentity_),
      published_(other.published_) {
    other.handle_ = INVALID_HANDLE_VALUE;
    other.path_.clear();
    other.createdIdentity_ = {};
    other.published_ = false;
}

OwnedTemporaryFile& OwnedTemporaryFile::operator=(OwnedTemporaryFile&& other) noexcept {
    if (this == &other) return *this;
    if (handle_ != INVALID_HANDLE_VALUE) {
        if (!published_) {
            (void)Abandon();
        } else {
            CloseHandle(handle_);
        }
    }
    handle_ = other.handle_;
    path_ = std::move(other.path_);
    createdIdentity_ = other.createdIdentity_;
    published_ = other.published_;
    other.handle_ = INVALID_HANDLE_VALUE;
    other.path_.clear();
    other.createdIdentity_ = {};
    other.published_ = false;
    return *this;
}

bool OwnedTemporaryFile::CreateAt(
    const std::wstring& path,
    DWORD shareMode,
    DWORD fileAttributes,
    OwnedTemporaryFile& result) noexcept {
    if (path.empty() || result.handle_ != INVALID_HANDLE_VALUE) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    HANDLE file = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES,
        shareMode,
        nullptr,
        CREATE_NEW,
        fileAttributes,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    const FileIdentityRecord identity = QueryFileHandleIdentity(file);
    if (!identity.valid || !identity.hasStableFileId) {
        const DWORD identityError = ERROR_INVALID_DATA;
        (void)MarkHandleForDeletion(file);
        CloseHandle(file);
        SetLastError(identityError);
        return false;
    }
    try {
        result.path_ = path;
    } catch (...) {
        (void)MarkHandleForDeletion(file);
        CloseHandle(file);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return false;
    }
    result.handle_ = file;
    result.createdIdentity_ = identity;
    result.published_ = false;
    return true;
}

bool OwnedTemporaryFile::CreateSibling(
    const std::wstring& destination,
    DWORD shareMode,
    DWORD fileAttributes,
    OwnedTemporaryFile& result) noexcept {
    if (destination.empty() || result.handle_ != INVALID_HANDLE_VALUE) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    try {
        for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
            const std::wstring candidate = MakeAtomicTemporaryPath(destination);
            if (CreateAt(candidate, shareMode, fileAttributes, result)) return true;
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) {
                SetLastError(error);
                return false;
            }
        }
    } catch (...) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return false;
    }
    SetLastError(ERROR_ALREADY_EXISTS);
    return false;
}

bool OwnedTemporaryFile::CaptureIdentity(FileIdentityRecord* captured) noexcept {
    if (handle_ == INVALID_HANDLE_VALUE || published_) {
        SetLastError(ERROR_INVALID_HANDLE);
        return false;
    }
    const FileIdentityRecord identity = QueryFileHandleIdentity(handle_);
    if (!identity.valid || !identity.hasStableFileId) {
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    createdIdentity_ = identity;
    if (captured) *captured = identity;
    return true;
}

bool OwnedTemporaryFile::Abandon() noexcept {
    if (handle_ == INVALID_HANDLE_VALUE) return true;
    if (published_) {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
        return true;
    }
    const bool marked = MarkHandleForDeletion(handle_);
    const BOOL closed = CloseHandle(handle_);
    handle_ = INVALID_HANDLE_VALUE;
    if (!marked) return false;
    return closed != FALSE;
}

bool OwnedTemporaryFile::CloseForExternalCommit() noexcept {
    if (handle_ == INVALID_HANDLE_VALUE) return true;
    const BOOL closed = CloseHandle(handle_);
    handle_ = INVALID_HANDLE_VALUE;
    return closed != FALSE;
}

bool OwnedTemporaryFile::RenameTo(
    const std::wstring& destination,
    bool replaceExisting,
    FileIdentityRecord* committedIdentity) noexcept {
    if (handle_ == INVALID_HANDLE_VALUE || published_ || destination.empty()) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    std::wstring fullDestination;
    try {
        fullDestination = FullPath(destination);
    } catch (...) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return false;
    }
    if (fullDestination.empty()) {
        SetLastError(ERROR_INVALID_NAME);
        return false;
    }
    const FileIdentityRecord before = QueryFileHandleIdentity(handle_);
    if (!before.valid || !before.hasStableFileId) {
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    const std::size_t nameBytes = fullDestination.size() * sizeof(wchar_t);
    if (nameBytes > static_cast<std::size_t>(std::numeric_limits<DWORD>::max()) -
            sizeof(FILE_RENAME_INFO)) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    try {
        std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
        auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
        rename->ReplaceIfExists = replaceExisting ? TRUE : FALSE;
        rename->RootDirectory = nullptr;
        rename->FileNameLength = static_cast<DWORD>(nameBytes);
        if (nameBytes != 0u) std::memcpy(rename->FileName, fullDestination.data(), nameBytes);
        if (!SetFileInformationByHandle(
                handle_, FileRenameInfo, rename, static_cast<DWORD>(buffer.size()))) {
            return false;
        }
    } catch (...) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return false;
    }

    // The rename succeeded.  Keep the handle as the publication authority even
    // if a post-rename identity query cannot confirm the result; path deletion
    // would be unsafe at this point.
    published_ = true;
    path_.swap(fullDestination);
    const FileIdentityRecord committed = QueryFileHandleIdentity(handle_);
    if (!SameStableFileObject(before, committed)) {
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    createdIdentity_ = committed;
    if (committedIdentity) *committedIdentity = committed;
    return true;
}

bool WriteFileBytes(
    const std::wstring& path,
    const void* data,
    std::size_t size,
    DWORD shareMode,
    DWORD fileAttributes,
    bool flushFileBuffers) noexcept {
    if (path.empty() || (!data && size != 0u)) return false;
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES, shareMode, nullptr, CREATE_ALWAYS,
        fileAttributes, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    bool ok = true;
    ok = WriteBytesToHandle(file, data, size);
    if (ok && flushFileBuffers) ok = FlushFileBuffers(file) != FALSE;
    if (!ok) (void)MarkHandleForDeletion(file);
    CloseHandle(file);
    return ok;
}

bool WriteFileAtomically(
    const std::wstring& path,
    const void* data,
    std::size_t size,
    const AtomicWriteOptions& options) noexcept {
    if (path.empty() || (!data && size != 0u)) return false;
    OwnedTemporaryFile temporary;
    if (!OwnedTemporaryFile::CreateSibling(
            path, options.shareMode, options.fileAttributes, temporary)) {
        return false;
    }
    if (!WriteBytesToHandle(temporary.handle(), data, size)) {
        (void)temporary.Abandon();
        return false;
    }
    if (options.flushFileBuffers || (options.moveFlags & MOVEFILE_WRITE_THROUGH) != 0u) {
        if (!FlushFileBuffers(temporary.handle())) {
            (void)temporary.Abandon();
            return false;
        }
    }
    if (!temporary.CaptureIdentity()) {
        (void)temporary.Abandon();
        return false;
    }
    FileIdentityRecord committed;
    if (!temporary.RenameTo(
            path, (options.moveFlags & MOVEFILE_REPLACE_EXISTING) != 0u, &committed)) {
        (void)temporary.Abandon();
        return false;
    }
    return committed.valid && committed.hasStableFileId;
}

} // namespace fasticc
