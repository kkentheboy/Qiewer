#include "file_commit_transaction.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <vector>

namespace fasticc {
namespace {

struct PublishedFileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit PublishedFileHandle(const std::wstring& staged)
        : value(CreateFileW(staged.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
              FILE_SHARE_READ | FILE_SHARE_DELETE,
              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ~PublishedFileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

bool QueryQuickFingerprint(const std::wstring& path, std::uint64_t& fingerprint) {
    fingerprint = 0u;
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
        CloseHandle(file);
        return false;
    }
    constexpr DWORD kSampleBytes = 64u * 1024u;
    std::vector<BYTE> buffer(kSampleBytes);
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](const BYTE* data, std::size_t count) {
        for (std::size_t index = 0; index < count; ++index) {
            hash ^= static_cast<std::uint64_t>(data[index]);
            hash *= 1099511628211ull;
        }
    };
    const std::uint64_t fileBytes = static_cast<std::uint64_t>(size.QuadPart);
    mix(reinterpret_cast<const BYTE*>(&fileBytes), sizeof(fileBytes));
    DWORD got = 0u;
    const DWORD headBytes = static_cast<DWORD>(std::min<std::uint64_t>(fileBytes, kSampleBytes));
    bool ok = true;
    if (headBytes > 0u) {
        ok = ReadFile(file, buffer.data(), headBytes, &got, nullptr) != FALSE && got == headBytes;
        if (ok) mix(buffer.data(), got);
    }
    if (ok && fileBytes > kSampleBytes) {
        LARGE_INTEGER offset{};
        offset.QuadPart = static_cast<LONGLONG>(fileBytes - std::min<std::uint64_t>(fileBytes, kSampleBytes));
        ok = SetFilePointerEx(file, offset, nullptr, FILE_BEGIN) != FALSE;
        if (ok) {
            got = 0u;
            const DWORD tailBytes = static_cast<DWORD>(std::min<std::uint64_t>(fileBytes, kSampleBytes));
            ok = ReadFile(file, buffer.data(), tailBytes, &got, nullptr) != FALSE && got == tailBytes;
            if (ok) mix(buffer.data(), got);
        }
    }
    CloseHandle(file);
    if (!ok) return false;
    fingerprint = hash;
    return true;
}

bool ProcessStillRunning(DWORD processId) {
    if (processId == 0u) return false;
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, processId);
    if (!process) return GetLastError() == ERROR_ACCESS_DENIED;
    const DWORD wait = WaitForSingleObject(process, 0u);
    CloseHandle(process);
    return wait == WAIT_TIMEOUT;
}

void CleanupStaleSiblingBackups(const std::filesystem::path& root) {
    std::error_code error;
    if (!std::filesystem::is_directory(root, error) || error) return;
    const std::wstring prefix = L"qiewer_undo_";
    for (std::filesystem::directory_iterator iterator(root, error), end;
         !error && iterator != end; iterator.increment(error)) {
        if (!iterator->is_regular_file(error) || error) continue;
        const std::wstring name = iterator->path().filename().wstring();
        if (name.rfind(prefix, 0u) != 0u) continue;
        const std::size_t pidEnd = name.find(L'_', prefix.size());
        if (pidEnd == std::wstring::npos) continue;
        const std::wstring pidText = name.substr(prefix.size(), pidEnd - prefix.size());
        wchar_t* parseEnd = nullptr;
        const unsigned long parsed = wcstoul(pidText.c_str(), &parseEnd, 10);
        if (!parseEnd || *parseEnd != L'\0' || parsed == 0ul ||
            parsed > std::numeric_limits<DWORD>::max()) {
            continue;
        }
        const DWORD ownerPid = static_cast<DWORD>(parsed);
        if (ownerPid == GetCurrentProcessId() || ProcessStillRunning(ownerPid)) continue;
        DeleteFileW(iterator->path().c_str());
    }
}

std::wstring UniqueBackupLeaf() {
    static std::atomic<std::uint64_t> sequence{0u};
    return std::wstring(L"qiewer_undo_") +
        std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" +
        std::to_wstring(sequence.fetch_add(1u, std::memory_order_relaxed)) + L".bak";
}

bool CaptureTimes(const std::wstring& path, FILETIME& creation, FILETIME& access, FILETIME& write) {
    HANDLE file = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const BOOL ok = GetFileTime(file, &creation, &access, &write);
    CloseHandle(file);
    return ok != FALSE;
}

void RestoreTimesBestEffort(
    const std::wstring& path,
    const FILETIME& creation,
    const FILETIME& access,
    const FILETIME& write) {
    HANDLE file = CreateFileW(
        path.c_str(), FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    SetFileTime(file, &creation, &access, &write);
    CloseHandle(file);
}

std::wstring Win32ErrorText(const wchar_t* prefix, DWORD error) {
    return std::wstring(prefix) + std::to_wstring(error);
}

} // namespace

FileCommitBackupResult FileCommitTransaction::CreateUndoCheckpoint(
    const std::wstring& source,
    const std::wstring& fallbackUndoRoot,
    const FileIdentityRecord* expectedIdentity) {
    FileCommitBackupResult result;
    if (source.empty() || GetFileAttributesW(source.c_str()) == INVALID_FILE_ATTRIBUTES) {
        result.error = L"源文件不存在，无法建立撤销备份。";
        return result;
    }
    const FileIdentityRecord identity = QueryFileIdentity(source);
    if (!identity.valid) {
        result.error = L"无法确认源文件身份，未建立撤销备份。";
        return result;
    }
    if (expectedIdentity && expectedIdentity->valid &&
        !SameFileIdentity(*expectedIdentity, identity)) {
        result.error = L"原文件已变化，未建立撤销备份。";
        return result;
    }

    std::uint64_t fingerprint = 0u;
    const bool haveFingerprint = QueryQuickFingerprint(source, fingerprint);
    const auto verifyTransition = [&](const std::wstring& backup) {
        const FileIdentityRecord after = QueryFileIdentity(source);
        if (!SameFileIdentityIgnoringChangeTime(identity, after)) {
            DeleteFileW(backup.c_str());
            return false;
        }
        if (haveFingerprint) {
            std::uint64_t afterFingerprint = 0u;
            if (!QueryQuickFingerprint(source, afterFingerprint) || afterFingerprint != fingerprint) {
                DeleteFileW(backup.c_str());
                return false;
            }
        }
        result.backupPath = backup;
        result.sourceIdentity = after;
        return true;
    };

    const std::filesystem::path sourceFolder = std::filesystem::path(source).parent_path();
    const std::filesystem::path siblingRoot = sourceFolder / L".qiewer_undo";
    std::error_code siblingError;
    const bool createdSiblingRoot = std::filesystem::create_directory(siblingRoot, siblingError);
    siblingError.clear();
    const bool siblingRootIsDirectory = std::filesystem::is_directory(siblingRoot, siblingError);
    if (!siblingError && siblingRootIsDirectory) {
        CleanupStaleSiblingBackups(siblingRoot);
        if (createdSiblingRoot) {
            const DWORD attributes = GetFileAttributesW(siblingRoot.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) == 0u) {
                SetFileAttributesW(siblingRoot.c_str(), attributes | FILE_ATTRIBUTE_HIDDEN);
            }
        }
        const std::filesystem::path sibling = siblingRoot / UniqueBackupLeaf();
        if (CreateHardLinkW(sibling.c_str(), source.c_str(), nullptr)) {
            if (verifyTransition(sibling.wstring())) return result;
            result.error = L"建立撤销备份后检测到源文件变化。";
            return result;
        }
        if (createdSiblingRoot) {
            std::error_code cleanupError;
            std::filesystem::remove(siblingRoot, cleanupError);
        }
    }

    if (fallbackUndoRoot.empty()) {
        result.error = L"当前文件系统不支持快速撤销备份。";
        return result;
    }
    const std::filesystem::path root(fallbackUndoRoot);
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error) {
        result.error = L"无法创建撤销备份目录。";
        return result;
    }
    const std::filesystem::path output = root /
        (std::filesystem::path(source).filename().wstring() + L"." + UniqueBackupLeaf());
    if (!CopyFileW(source.c_str(), output.c_str(), FALSE)) {
        result.error = Win32ErrorText(L"无法复制撤销备份，Windows 错误代码：", GetLastError());
        return result;
    }
    if (!verifyTransition(output.wstring())) {
        result.error = L"建立撤销备份后检测到源文件变化。";
        return result;
    }
    return result;
}

void FileCommitTransaction::DeleteUndoCheckpoint(const std::wstring& backup) noexcept {
    if (backup.empty()) return;
    DeleteFileW(backup.c_str());
    const std::filesystem::path parent = std::filesystem::path(backup).parent_path();
    if (_wcsicmp(parent.filename().c_str(), L".qiewer_undo") == 0) {
        std::error_code error;
        std::filesystem::remove(parent, error);
    }
}

FileCommitPublishResult FileCommitTransaction::ReplaceSource(
    const std::wstring& source,
    const std::wstring& stagedPath,
    const FileIdentityRecord* expectedIdentity,
    bool preserveTimes) {
    FileCommitPublishResult result;
    if (source.empty() || stagedPath.empty()) {
        result.error = L"提交路径无效。";
        return result;
    }
    const auto sourceStillExpected = [&]() {
        return !expectedIdentity || !expectedIdentity->valid ||
            SameFileIdentity(*expectedIdentity, QueryFileIdentity(source));
    };
    const auto rejectStaleSource = [&]() {
        DeleteFileW(stagedPath.c_str());
        result.error = L"原文件在提交前已被其他程序修改，本次提交已取消。";
    };
    if (!sourceStillExpected()) {
        rejectStaleSource();
        return result;
    }

    FILETIME creation{};
    FILETIME access{};
    FILETIME write{};
    const bool haveTimes = preserveTimes && CaptureTimes(source, creation, access, write);

    PublishedFileHandle publishedFile(stagedPath);
    BOOL replaced = ReplaceFileW(
        source.c_str(), stagedPath.c_str(), nullptr,
        REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr);
    DWORD error = replaced ? ERROR_SUCCESS : GetLastError();
    if (!replaced) {
        // ReplaceFileW may fail because another process temporarily owns a handle.
        // Revalidate the exact source before every fallback publication attempt so
        // a delayed retry cannot overwrite a file that changed while we waited.
        if (!sourceStillExpected()) {
            rejectStaleSource();
            return result;
        }
        replaced = MoveFileExW(
            stagedPath.c_str(), source.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!replaced) error = GetLastError();
    }
    if (!replaced &&
        (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ||
         error == ERROR_ACCESS_DENIED)) {
        for (int attempt = 0; attempt < 3 && !replaced; ++attempt) {
            Sleep(35u * static_cast<DWORD>(attempt + 1));
            if (!sourceStillExpected()) {
                rejectStaleSource();
                return result;
            }
            replaced = MoveFileExW(
                stagedPath.c_str(), source.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            if (!replaced) error = GetLastError();
        }
    }
    if (!replaced) {
        DeleteFileW(stagedPath.c_str());
        result.errorCode = error;
        result.error = Win32ErrorText(L"无法覆盖源文件，Windows 错误代码：", error);
        return result;
    }
    if (haveTimes) {
        if (publishedFile.value != INVALID_HANDLE_VALUE)
            SetFileTime(publishedFile.value, &creation, &access, &write);
        else RestoreTimesBestEffort(source, creation, access, write);
    }
    result.committed = true;
    result.committedPath = source;
    result.committedIdentity = QueryFileHandleIdentity(publishedFile.value);
    return result;
}

FileCommitPublishResult FileCommitTransaction::PublishNew(
    const std::wstring& stagedPath,
    const std::wstring& destination) {
    FileCommitPublishResult result;
    if (stagedPath.empty() || destination.empty()) {
        result.error = L"提交路径无效。";
        return result;
    }
    if (GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(stagedPath.c_str());
        result.errorCode = ERROR_FILE_EXISTS;
        result.error = L"目标文件已经存在，未覆盖任何文件。";
        return result;
    }
    PublishedFileHandle publishedFile(stagedPath);
    if (!MoveFileExW(stagedPath.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = GetLastError();
        DeleteFileW(stagedPath.c_str());
        result.errorCode = error;
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
            result.error = L"保存目标已被其他程序创建，本次保存已取消，未覆盖该文件。";
        } else {
            result.error = Win32ErrorText(L"无法发布保存文件，Windows 错误代码：", error);
        }
        return result;
    }
    result.committed = true;
    result.committedPath = destination;
    result.committedIdentity = QueryFileHandleIdentity(publishedFile.value);
    return result;
}

} // namespace fasticc
