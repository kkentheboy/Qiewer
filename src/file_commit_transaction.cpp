#include "file_commit_transaction.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <vector>

namespace fasticc {
namespace {

struct ScopedFileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;

    ScopedFileHandle() = default;
    explicit ScopedFileHandle(HANDLE handle) noexcept : value(handle) {}
    ScopedFileHandle(const ScopedFileHandle&) = delete;
    ScopedFileHandle& operator=(const ScopedFileHandle&) = delete;
    ~ScopedFileHandle() { reset(); }

    void reset(HANDLE replacement = INVALID_HANDLE_VALUE) noexcept {
        if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = replacement;
    }
};

std::wstring UniqueBackupLeaf() {
    static std::atomic<std::uint64_t> sequence{0u};
    return std::wstring(L"qiewer_undo_") +
        std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" +
        std::to_wstring(sequence.fetch_add(1u, std::memory_order_relaxed)) + L".bak";
}

std::wstring Win32ErrorText(const wchar_t* prefix, DWORD error) {
    return std::wstring(prefix) + std::to_wstring(error);
}

bool SameStableFileObject(
    const FileIdentityRecord& left,
    const FileIdentityRecord& right) noexcept {
    return left.valid && right.valid && left.hasStableFileId && right.hasStableFileId &&
        left.volumeSerialNumber == right.volumeSerialNumber &&
        left.fileIndex == right.fileIndex;
}

HANDLE OpenExclusiveDeleteHandle(const std::wstring& path) noexcept {
    return CreateFileW(
        path.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

bool RenameFileHandleWithoutReplacement(
    HANDLE file,
    const std::wstring& destination,
    DWORD& error) {
    error = ERROR_SUCCESS;
    if (file == INVALID_HANDLE_VALUE || destination.empty()) {
        error = ERROR_INVALID_PARAMETER;
        return false;
    }
    const std::size_t nameBytes = destination.size() * sizeof(wchar_t);
    if (nameBytes > static_cast<std::size_t>(std::numeric_limits<DWORD>::max()) -
            sizeof(FILE_RENAME_INFO)) {
        error = ERROR_FILENAME_EXCED_RANGE;
        return false;
    }
    std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    rename->ReplaceIfExists = FALSE;
    rename->RootDirectory = nullptr;
    rename->FileNameLength = static_cast<DWORD>(nameBytes);
    if (nameBytes != 0u) {
        std::memcpy(rename->FileName, destination.data(), nameBytes);
    }
    if (!SetFileInformationByHandle(
            file, FileRenameInfo, rename, static_cast<DWORD>(buffer.size()))) {
        error = GetLastError();
        return false;
    }
    return true;
}

std::wstring RecycleStagingPath(
    const std::wstring& source,
    std::uint64_t sequence) {
    const std::filesystem::path sourcePath(source);
    const std::filesystem::path parent = sourcePath.parent_path().empty()
        ? std::filesystem::path(L".") : sourcePath.parent_path();
    const std::wstring leaf = L".qiewer_recycle_" +
        std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" +
        std::to_wstring(sequence) + L".staging";
    return (parent / leaf).wstring();
}

enum class StagedObjectState : std::uint8_t {
    Missing,
    SameObject,
    DifferentObject,
    Unknown,
};

StagedObjectState InspectStagedObject(
    const std::wstring& stagingPath,
    const FileIdentityRecord& stagedIdentity) noexcept {
    const DWORD attributes = GetFileAttributesW(stagingPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return StagedObjectState::Missing;
        }
        return StagedObjectState::Unknown;
    }
    const FileIdentityRecord current = QueryFileIdentity(stagingPath, false);
    if (!current.valid || !current.hasStableFileId) return StagedObjectState::Unknown;
    return SameStableFileObject(stagedIdentity, current)
        ? StagedObjectState::SameObject : StagedObjectState::DifferentObject;
}

bool RecoverStagedObject(
    const std::wstring& source,
    const std::wstring& stagingPath,
    const FileIdentityRecord& stagedIdentity,
    FileCommitRecycleResult& result) {
    try {
        ScopedFileHandle staging(OpenExclusiveDeleteHandle(stagingPath));
        if (staging.value == INVALID_HANDLE_VALUE) {
            result.errorCode = GetLastError();
            result.recoveryPath = stagingPath;
            result.error = Win32ErrorText(L"无法重新取得回收暂存对象，暂存路径已保留。Windows 错误代码：", result.errorCode);
            return false;
        }

        const FileIdentityRecord current = QueryFileHandleIdentity(staging.value);
        if (!SameStableFileObject(stagedIdentity, current)) {
            result.errorCode = ERROR_INVALID_DATA;
            result.recoveryPath = stagingPath;
            result.error = L"回收暂存路径上的对象身份已变化，未触碰该对象。";
            return false;
        }

        DWORD renameError = ERROR_SUCCESS;
        const bool restored = RenameFileHandleWithoutReplacement(staging.value, source, renameError);
        if (!restored) {
            result.errorCode = renameError;
            result.recoveryPath = stagingPath;
            result.error = Win32ErrorText(L"原路径无法安全恢复，回收暂存路径已保留。Windows 错误代码：", renameError);
            return false;
        }

        const FileIdentityRecord restoredIdentity = QueryFileHandleIdentity(staging.value);
        if (!SameStableFileObject(stagedIdentity, restoredIdentity)) {
            result.errorCode = ERROR_INVALID_DATA;
            result.recoveryPath = source;
            result.error = L"恢复后的源文件身份无法确认，请保留当前源文件并人工核对。";
            return false;
        }
        result.recoveryPath.clear();
        return true;
    } catch (...) {
        result.errorCode = ERROR_FUNCTION_FAILED;
        result.recoveryPath = stagingPath;
        result.error = L"回收恢复发生异常，暂存路径已保留。";
        return false;
    }
}

} // namespace

FileCommitBackupResult FileCommitTransaction::CreateUndoCheckpoint(
    const std::wstring& source,
    const std::wstring& fallbackUndoRoot,
    const FileIdentityRecord* expectedIdentity) {
    FileCommitBackupResult result;
    if (source.empty()) {
        result.error = L"源文件路径无效，未建立撤销备份。";
        return result;
    }

    // Deny write and delete sharing for the lifetime of the physical copy.
    // Any already-open writer makes this open fail rather than producing a
    // mutable or torn Undo checkpoint. The read lease also pins the pathname.
    ScopedFileHandle sourceHandle(CreateFileW(
        source.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (sourceHandle.value == INVALID_HANDLE_VALUE) {
        result.error = Win32ErrorText(
            L"无法独占读取源文件（可能正在被其他程序编辑），未建立撤销备份。Windows 错误代码：",
            GetLastError());
        return result;
    }
    const FileIdentityRecord identity = QueryFileHandleIdentity(sourceHandle.value);
    if (!identity.valid || !identity.hasStableFileId ||
        (expectedIdentity && expectedIdentity->valid &&
         !SameFileIdentity(*expectedIdentity, identity))) {
        result.error = L"无法确认未变化的源文件身份，未建立撤销备份。";
        return result;
    }

    const auto tryIndependentCopy = [&](const std::filesystem::path& directory) {
        // Keep space available for unrelated user/system writes. This is only
        // a preflight reserve, not a substitute for handling ERROR_DISK_FULL.
        constexpr std::uint64_t kFreeSpaceReserve = 128ull * 1024ull * 1024ull;
        ULARGE_INTEGER freeBytes{};
        if (!GetDiskFreeSpaceExW(directory.c_str(), &freeBytes, nullptr, nullptr) ||
            identity.fileSize > (std::numeric_limits<std::uint64_t>::max)() - kFreeSpaceReserve ||
            freeBytes.QuadPart < identity.fileSize + kFreeSpaceReserve) {
            result.error = L"磁盘可用空间不足以安全创建独立撤销副本（需为其他写入预留空间）。";
            return false;
        }
        const std::wstring ready = (directory / UniqueBackupLeaf()).wstring();
        const FileCommitPublishResult published = RestoreCheckpointNew(source, ready);
        if (!published.committed) {
            result.error = published.error.empty()
                ? L"无法创建独立撤销副本。" : published.error;
            return false;
        }
        const FileIdentityRecord sourceAfter = QueryFileHandleIdentity(sourceHandle.value);
        const FileIdentityRecord pathAfter = QueryFileIdentity(source);
        const FileIdentityRecord& copyIdentity = published.committedIdentity;
        const bool valid = copyIdentity.valid && copyIdentity.hasStableFileId &&
            copyIdentity.fileSize == identity.fileSize &&
            !SameStableFileObject(copyIdentity, identity) &&
            SameFileIdentity(identity, sourceAfter) &&
            SameFileIdentity(identity, pathAfter);
        if (!valid) {
            // Only delete the actual checkpoint we just created, never a
            // third-party object that may occupy its pathname.
            DeleteOwnedFile(ready, copyIdentity);
            result.error = L"复制期间源文件或撤销副本身份无法验证，未建立撤销备份。";
            return false;
        }
        result.backupPath = ready;
        result.sourceIdentity = sourceAfter;
        result.error.clear();
        return true;
    };

    const std::filesystem::path sourceFolder = std::filesystem::path(source).parent_path();
    const std::filesystem::path siblingRoot = sourceFolder / L".qiewer_undo";
    std::error_code directoryError;
    const bool createdSiblingRoot = std::filesystem::create_directory(siblingRoot, directoryError);
    directoryError.clear();
    if (std::filesystem::is_directory(siblingRoot, directoryError) && !directoryError) {
        if (createdSiblingRoot) {
            const DWORD attributes = GetFileAttributesW(siblingRoot.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) == 0u) {
                SetFileAttributesW(siblingRoot.c_str(), attributes | FILE_ATTRIBUTE_HIDDEN);
            }
        }
        if (tryIndependentCopy(siblingRoot)) return result;
    }

    // A fallback root may be on another volume. Its backup is still a real
    // copy, never a hard link. The exclusive source lease remains held.
    if (!fallbackUndoRoot.empty()) {
        const std::filesystem::path fallbackRoot(fallbackUndoRoot);
        std::error_code fallbackError;
        std::filesystem::create_directories(fallbackRoot, fallbackError);
        if (!fallbackError && tryIndependentCopy(fallbackRoot)) return result;
    }
    if (result.error.empty()) result.error = L"无法为当前文件建立独立撤销备份。";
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

bool FileCommitTransaction::DeleteOwnedFile(
    const std::wstring& path,
    const FileIdentityRecord& expectedIdentity) noexcept {
    if (path.empty() || !expectedIdentity.valid || !expectedIdentity.hasStableFileId) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    ScopedFileHandle file(OpenExclusiveDeleteHandle(path));
    if (file.value == INVALID_HANDLE_VALUE) return false;
    const FileIdentityRecord current = QueryFileHandleIdentity(file.value);
    if (!SameFileIdentity(expectedIdentity, current) ||
        !SameStableFileObject(expectedIdentity, current)) {
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    if (!SetFileInformationByHandle(
            file.value, FileDispositionInfo, &disposition, sizeof(disposition))) {
        return false;
    }
    return true;
}

FileCommitPublishResult FileCommitTransaction::RestoreCheckpointNew(
    const std::wstring& checkpoint,
    const std::wstring& destination) {
    FileCommitPublishResult result;
    if (checkpoint.empty() || destination.empty()) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"撤销备份或目标路径无效。";
        return result;
    }
    // This handle is the source of every ReadFile. Never reopen checkpoint
    // by pathname for the data copy (rename/alias races).
    ScopedFileHandle source(CreateFileW(
        checkpoint.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (source.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法保护撤销备份。Windows 错误代码：", result.errorCode);
        return result;
    }
    const FileIdentityRecord before = QueryFileHandleIdentity(source.value);
    if (!before.valid || !before.hasStableFileId) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"撤销备份缺少稳定文件身份。";
        return result;
    }

    static std::atomic<std::uint64_t> restoreSequence{0u};
    const std::filesystem::path parent = std::filesystem::path(destination).parent_path();
    ScopedFileHandle stage;
    std::wstring stagingPath;
    DWORD openError = ERROR_ALREADY_EXISTS;
    for (unsigned attempt = 0; attempt < 64u; ++attempt) {
        stagingPath = (parent / (L".qiewer_undo_restore_" +
            std::to_wstring(GetCurrentProcessId()) + L"_" +
            std::to_wstring(GetTickCount64()) + L"_" +
            std::to_wstring(restoreSequence.fetch_add(1u, std::memory_order_relaxed)) +
            L".staging")).wstring();
        stage.reset(CreateFileW(
            stagingPath.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
            FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (stage.value != INVALID_HANDLE_VALUE) break;
        openError = GetLastError();
        if (openError != ERROR_ALREADY_EXISTS && openError != ERROR_FILE_EXISTS) break;
    }
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = openError;
        result.error = Win32ErrorText(L"无法创建恢复暂存对象。Windows 错误代码：", openError);
        return result;
    }
    const auto discardOwnedStage = [&]() {
        FILE_DISPOSITION_INFO disposition{};
        disposition.DeleteFile = TRUE;
        SetFileInformationByHandle(
            stage.value, FileDispositionInfo, &disposition, sizeof(disposition));
    };

    constexpr DWORD kChunk = 1024u * 1024u;
    std::vector<BYTE> buffer(kChunk);
    std::uint64_t copied = 0u;
    bool ok = true;
    DWORD failure = ERROR_SUCCESS;
    for (;;) {
        DWORD read = 0u;
        if (!ReadFile(source.value, buffer.data(), kChunk, &read, nullptr)) {
            failure = GetLastError();
            ok = false;
            break;
        }
        if (read == 0u) break;
        DWORD offset = 0u;
        while (offset < read) {
            DWORD written = 0u;
            if (!WriteFile(stage.value, buffer.data() + offset,
                    read - offset, &written, nullptr) || written == 0u) {
                failure = GetLastError();
                if (failure == ERROR_SUCCESS) failure = ERROR_WRITE_FAULT;
                ok = false;
                break;
            }
            offset += written;
        }
        if (!ok) break;
        copied += read;
    }
    if (ok && !FlushFileBuffers(stage.value)) {
        failure = GetLastError();
        ok = false;
    }
    const FileIdentityRecord sourceAfter = QueryFileHandleIdentity(source.value);
    const FileIdentityRecord stageIdentity = QueryFileHandleIdentity(stage.value);
    if (ok && (copied != before.fileSize ||
        !SameFileIdentity(before, sourceAfter) ||
        !stageIdentity.valid || !stageIdentity.hasStableFileId ||
        stageIdentity.fileSize != copied ||
        SameStableFileObject(before, stageIdentity))) {
        failure = ERROR_INVALID_DATA;
        ok = false;
    }
    if (!ok) {
        discardOwnedStage();
        result.errorCode = failure;
        result.error = Win32ErrorText(L"恢复副本准备或核验失败。Windows 错误代码：", failure);
        return result;
    }

    // The DELETE-capable handle identifies the staged object throughout the
    // non-replacing rename; another process cannot claim its identity.
    DWORD renameError = ERROR_SUCCESS;
    if (!RenameFileHandleWithoutReplacement(stage.value, destination, renameError)) {
        discardOwnedStage();
        result.errorCode = renameError;
        result.error = Win32ErrorText(L"目标已被占用或无法无覆盖恢复。Windows 错误代码：", renameError);
        return result;
    }
    const FileIdentityRecord committed = QueryFileHandleIdentity(stage.value);
    if (!SameStableFileObject(stageIdentity, committed)) {
        // Rename may already have committed. Do not delete by either name.
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"恢复文件已发布，但提交对象身份无法确认；备份保留供人工核对。";
        return result;
    }
    result.committed = true;
    result.committedPath = destination;
    result.committedIdentity = committed;
    return result;
}

FileCommitPublishResult FileCommitTransaction::ReplaceSource(
    const std::wstring& source,
    const std::wstring& stagedPath,
    const FileIdentityRecord* expectedIdentity,
    bool preserveTimes,
    const FileIdentityRecord* expectedStaged) {
    FileCommitPublishResult result;
    if (source.empty() || stagedPath.empty() || !expectedIdentity ||
        !expectedIdentity->valid || !expectedIdentity->hasStableFileId) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"原位保存缺少源文件稳定版本身份，未覆盖任何文件。";
        return result;
    }

    // Both open handles reject external write/delete sharing while the
    // transaction moves the exact objects, not pathnames checked earlier.
    ScopedFileHandle original(OpenExclusiveDeleteHandle(source));
    if (original.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法锁定原始文件对象：", result.errorCode);
        return result;
    }
    const FileIdentityRecord before = QueryFileHandleIdentity(original.value);
    if (!SameStableFileObject(*expectedIdentity, before) ||
        !SameFileIdentity(*expectedIdentity, before)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"源文件的实际对象或版本已变更，拒绝覆盖。";
        return result;
    }

    ScopedFileHandle stage(CreateFileW(
        stagedPath.c_str(), DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法保护暂存对象：", result.errorCode);
        return result;
    }
    const FileIdentityRecord prepared = QueryFileHandleIdentity(stage.value);
    if (!prepared.valid || !prepared.hasStableFileId ||
        SameStableFileObject(before, prepared) ||
        (expectedStaged && (!expectedStaged->valid || !expectedStaged->hasStableFileId ||
            !SameFileIdentity(*expectedStaged, prepared)))) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"暂存对象身份不可用或与原文件共享对象，拒绝覆盖。";
        return result;
    }

    FILETIME creation{}, access{}, write{};
    if (preserveTimes && GetFileTime(original.value, &creation, &access, &write)) {
        if (!SetFileTime(stage.value, &creation, &access, &write)) {
            result.errorCode = GetLastError();
            result.error = L"暂存文件时间信息无法安全保留，拒绝覆盖。";
            return result;
        }
    }

    // Persist recovery intent BEFORE moving the original. A crash between
    // these two handle renames leaves the original object in the recorded
    // recovery path. Do not infer success from the destination pathname.
    static std::atomic<std::uint64_t> transactionSequence{0u};
    const std::filesystem::path parent = std::filesystem::path(source).parent_path();
    std::wstring recoveryPath, journalPath;
    ScopedFileHandle journal;
    for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
        const std::wstring token = std::to_wstring(GetCurrentProcessId()) + L"_" +
            std::to_wstring(GetTickCount64()) + L"_" +
            std::to_wstring(transactionSequence.fetch_add(1u, std::memory_order_relaxed));
        recoveryPath = (parent / (L".qiewer_replace_" + token + L".recovery")).wstring();
        journalPath = (parent / (L".qiewer_replace_" + token + L".journal")).wstring();
        journal.reset(CreateFileW(journalPath.c_str(), GENERIC_WRITE | DELETE,
            FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (journal.value != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) {
            result.errorCode = error;
            result.error = Win32ErrorText(L"无法建立恢复责任记录：", error);
            return result;
        }
    }
    if (journal.value == INVALID_HANDLE_VALUE) {
        result.errorCode = ERROR_ALREADY_EXISTS;
        result.error = L"无法取得唯一恢复事务记录名。";
        return result;
    }
    const auto disposition = [](HANDLE object) {
        FILE_DISPOSITION_INFO info{};
        info.DeleteFile = TRUE;
        return SetFileInformationByHandle(object, FileDispositionInfo,
            &info, sizeof(info)) != FALSE;
    };
    const auto clearJournal = [&]() { return disposition(journal.value); };
    std::wstring intent = L"QIEWER_REPLACE_V1\r\nsource=" + source +
        L"\r\nrecovery=" + recoveryPath + L"\r\nstage=" + stagedPath +
        L"\r\nvolume=" + std::to_wstring(before.volumeSerialNumber) +
        L"\r\nfileid=" + std::to_wstring(before.fileIndex) + L"\r\n";
    DWORD written = 0u;
    const std::size_t bytes = intent.size() * sizeof(wchar_t);
    if (bytes > (std::numeric_limits<DWORD>::max)() ||
        !WriteFile(journal.value, intent.data(), static_cast<DWORD>(bytes),
            &written, nullptr) || written != bytes ||
        !FlushFileBuffers(journal.value)) {
        result.errorCode = GetLastError();
        if (result.errorCode == ERROR_SUCCESS) result.errorCode = ERROR_WRITE_FAULT;
        result.error = L"持久恢复记录写入失败，未移动或覆盖原文件。";
        clearJournal();
        return result;
    }

    DWORD renameError = ERROR_SUCCESS;
    if (!RenameFileHandleWithoutReplacement(original.value, recoveryPath, renameError)) {
        result.errorCode = renameError;
        result.error = Win32ErrorText(L"无法安全移动原件，原路径未提交：", renameError);
        clearJournal();
        return result;
    }
    if (!RenameFileHandleWithoutReplacement(stage.value, source, renameError)) {
        // A competing file may have occupied source. NEVER use replace-existing
        // for rollback or publication, and never delete the competing object.
        DWORD restoreError = ERROR_SUCCESS;
        const bool restored = RenameFileHandleWithoutReplacement(
            original.value, source, restoreError);
        if (restored) {
            clearJournal();
            result.errorCode = renameError;
            result.error = Win32ErrorText(L"目标被占用或发布失败，原件已无覆盖恢复：", renameError);
        } else {
            result.errorCode = restoreError;
            result.recoveryPath = recoveryPath;
            result.error = L"发布失败且原路径被占用；原文件和持久事务记录保留于：" +
                recoveryPath + L"；" + journalPath;
        }
        return result;
    }

    const FileIdentityRecord committed = QueryFileHandleIdentity(stage.value);
    if (!SameStableFileObject(prepared, committed)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.recoveryPath = recoveryPath;
        result.error = L"发布结果无法确认，未销毁原文件恢复件：" + recoveryPath +
            L"；事务记录：" + journalPath;
        return result;
    }

    result.committed = true;
    result.committedPath = source;
    result.committedIdentity = committed;
    if (disposition(original.value)) {
        if (!clearJournal()) {
            result.error = L"提交已完成，但恢复事务记录清理失败：" + journalPath;
        }
    } else {
        // Source is safely committed, but its predecessor remains an owned
        // recovery object until a separate, identity-checked cleanup.
        result.recoveryPath = recoveryPath;
        result.error = L"提交成功，但旧源恢复件和事务记录仍需检查：" +
            recoveryPath + L"；" + journalPath;
    }
    return result;
}

FileCommitPublishResult FileCommitTransaction::PublishNew(
    const std::wstring& stagedPath,
    const std::wstring& destination,
    const FileIdentityRecord* expectedStaged) {
    FileCommitPublishResult result;
    if (stagedPath.empty() || destination.empty()) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"提交路径无效。";
        return result;
    }
    ScopedFileHandle stage(OpenExclusiveDeleteHandle(stagedPath));
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法取得暂存文件句柄：", result.errorCode);
        return result;
    }
    const FileIdentityRecord before = QueryFileHandleIdentity(stage.value);
    if (!before.valid || !before.hasStableFileId ||
        (expectedStaged && (!expectedStaged->valid || !expectedStaged->hasStableFileId ||
            !SameFileIdentity(*expectedStaged, before)))) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"暂存文件没有稳定对象身份。";
        return result;
    }
    DWORD error = ERROR_SUCCESS;
    if (!RenameFileHandleWithoutReplacement(stage.value, destination, error)) {
        FILE_DISPOSITION_INFO cleanup{};
        cleanup.DeleteFile = TRUE;
        SetFileInformationByHandle(stage.value, FileDispositionInfo, &cleanup, sizeof(cleanup));
        result.errorCode = error;
        result.error = Win32ErrorText(L"目标无法无覆盖发布：", error);
        return result;
    }
    const FileIdentityRecord committed = QueryFileHandleIdentity(stage.value);
    if (!SameStableFileObject(before, committed)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"发布操作已经返回，但提交对象身份未确认；不得按路径回滚。";
        return result;
    }
    result.committed = true;
    result.committedPath = destination;
    result.committedIdentity = committed;
    return result;
}

FileCommitRecycleResult FileCommitTransaction::RecycleSource(
    const std::wstring& source,
    const FileIdentityRecord* expectedIdentity,
    const RecoverableRecycleCallback& recoverableRecycleCallback) {
    FileCommitRecycleResult result;
    if (source.empty() || !expectedIdentity || !expectedIdentity->valid ||
        !expectedIdentity->hasStableFileId || !recoverableRecycleCallback) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"回收源文件前无法确认稳定的源文件身份。";
        return result;
    }

    ScopedFileHandle sourceHandle(OpenExclusiveDeleteHandle(source));
    if (sourceHandle.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法以独占删除权限打开源文件。Windows 错误代码：", result.errorCode);
        return result;
    }

    const FileIdentityRecord openedIdentity = QueryFileHandleIdentity(sourceHandle.value);
    if (!SameFileIdentity(*expectedIdentity, openedIdentity)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"源文件身份已变化或缺少稳定文件编号，未执行回收。";
        return result;
    }

    static std::atomic<std::uint64_t> stagingSequence{0u};
    std::wstring stagingPath;
    std::wstring journalPath;
    FileIdentityRecord stagedIdentity{};
    DWORD renameError = ERROR_SUCCESS;
    bool renamed = false;
    ScopedFileHandle journal;
    const auto clearJournal = [&]() {
        if (journal.value == INVALID_HANDLE_VALUE) return false;
        FILE_DISPOSITION_INFO dispose{};
        dispose.DeleteFile = TRUE;
        return SetFileInformationByHandle(
            journal.value, FileDispositionInfo, &dispose, sizeof(dispose)) != FALSE;
    };
    try {
        for (unsigned int attempt = 0u; attempt < 64u; ++attempt) {
            stagingPath = RecycleStagingPath(
                source, stagingSequence.fetch_add(1u, std::memory_order_relaxed));
            journalPath = stagingPath + L".journal";
            result.recoveryPath = stagingPath;
            // Durable intent MUST precede the source-to-stage rename. An
            // interrupted process cannot rely on a transient in-memory path.
            journal.reset(CreateFileW(journalPath.c_str(),
                GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL, nullptr));
            if (journal.value == INVALID_HANDLE_VALUE) {
                renameError = GetLastError();
                if (renameError == ERROR_ALREADY_EXISTS || renameError == ERROR_FILE_EXISTS)
                    continue;
                break;
            }
            const std::wstring intent =
                L"QIEWER_RECYCLE_V1\r\nsource=" + source +
                L"\r\nstaging=" + stagingPath +
                L"\r\nvolume=" + std::to_wstring(openedIdentity.volumeSerialNumber) +
                L"\r\nfileid=" + std::to_wstring(openedIdentity.fileIndex) + L"\r\n";
            const std::size_t bytes = intent.size() * sizeof(wchar_t);
            DWORD written = 0u;
            if (bytes > (std::numeric_limits<DWORD>::max)() ||
                !WriteFile(journal.value, intent.data(), static_cast<DWORD>(bytes),
                    &written, nullptr) || written != bytes ||
                !FlushFileBuffers(journal.value)) {
                renameError = GetLastError();
                if (renameError == ERROR_SUCCESS) renameError = ERROR_WRITE_FAULT;
                clearJournal();
                break;
            }
            if (RenameFileHandleWithoutReplacement(sourceHandle.value, stagingPath, renameError)) {
                renamed = true;
                break;
            }
            clearJournal();
            journal.reset();
            if (renameError != ERROR_ALREADY_EXISTS && renameError != ERROR_FILE_EXISTS) break;
        }
        if (!renamed) {
            sourceHandle.reset();
            result.recoveryPath.clear();
            result.errorCode = renameError == ERROR_SUCCESS ? ERROR_FUNCTION_FAILED : renameError;
            result.error = Win32ErrorText(L"无法将源文件移入私有回收暂存路径。Windows 错误代码：", result.errorCode);
            return result;
        }

        stagedIdentity = QueryFileHandleIdentity(sourceHandle.value);
        if (!SameStableFileObject(openedIdentity, stagedIdentity)) {
            DWORD restoreError = ERROR_SUCCESS;
            const bool restored = RenameFileHandleWithoutReplacement(sourceHandle.value, source, restoreError);
            if (restored) {
                renamed = false;
                result.recoveryPath.clear();
            }
            sourceHandle.reset();
            result.errorCode = restored ? ERROR_INVALID_DATA : restoreError;
            result.error = restored
                ? L"回收暂存对象身份无法确认，源文件已恢复。"
                : Win32ErrorText(L"回收暂存对象身份无法确认且源文件无法恢复，暂存路径已保留。Windows 错误代码：", restoreError);
            return result;
        }
        sourceHandle.reset();
    } catch (...) {
        sourceHandle.reset();
        result.errorCode = ERROR_FUNCTION_FAILED;
        result.error = L"回收暂存过程发生异常。";
        if (!renamed) {
            result.recoveryPath.clear();
            return result;
        }
        // The path was captured before the rename. Recovery uses the same
        // staged object and never overwrites a newly-created source path.
        try {
            if (RecoverStagedObject(source, stagingPath, stagedIdentity, result)) {
                result.recoveryPath.clear();
                clearJournal();
            }
        } catch (...) {
            result.recoveryPath = stagingPath;
            result.error = L"回收暂存过程发生异常，暂存路径已保留。";
        }
        return result;
    }

    bool callbackSucceeded = false;
    try {
        callbackSucceeded = recoverableRecycleCallback(stagingPath);
    } catch (...) {
        result.errorCode = ERROR_FUNCTION_FAILED;
        result.error = L"回收适配器发生异常。";
    }

    const StagedObjectState stagedState = InspectStagedObject(stagingPath, stagedIdentity);
    if (stagedState == StagedObjectState::Missing) {
        result.recoveryPath.clear();
        if (callbackSucceeded) {
            result.recycled = true;
            result.errorCode = ERROR_SUCCESS;
            result.error.clear();
            clearJournal();
            return result;
        }
        if (result.errorCode == ERROR_SUCCESS) result.errorCode = ERROR_FUNCTION_FAILED;
        result.error = L"回收适配器失败且暂存对象已失踪；持久事务记录保留：" + journalPath;
        return result;
    }

    if (stagedState == StagedObjectState::DifferentObject) {
        result.errorCode = ERROR_INVALID_DATA;
        result.recoveryPath.clear();
        result.error = L"回收暂存路径上的对象身份已变化，未删除或覆盖第三方文件。";
        return result;
    }
    if (stagedState == StagedObjectState::Unknown) {
        result.errorCode = ERROR_INVALID_DATA;
        result.recoveryPath = stagingPath;
        result.error = L"无法确认回收暂存对象是否已离开，暂存路径已保留。";
        return result;
    }

    if (result.errorCode == ERROR_SUCCESS) {
        result.errorCode = callbackSucceeded ? ERROR_FUNCTION_FAILED : ERROR_OPERATION_ABORTED;
    }
    if (result.error.empty()) {
        result.error = callbackSucceeded
            ? L"回收适配器未移走暂存对象，源文件正在恢复。"
            : L"回收操作已取消，源文件正在恢复。";
    }
    if (RecoverStagedObject(source, stagingPath, stagedIdentity, result)) {
        result.recoveryPath.clear();
        clearJournal();
    } else {
        result.error += L"; persistent recovery journal=" + journalPath;
    }
    return result;
}

} // namespace fasticc
