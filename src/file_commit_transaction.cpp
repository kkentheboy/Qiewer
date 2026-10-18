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
    return std::wstring(L"qiewer_recovery_") +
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

// A source-lock failure happens before ReplaceSource has acquired its normal
// stage handle.  If the caller supplied the identity captured after encoding,
// reopen the stage and delete only that exact object.  Without that identity a
// pathname may now resolve to a third-party file, so retain the path for the
// caller instead of deleting by name.
bool TryDeleteExpectedStage(
    const std::wstring& stagedPath,
    const FileIdentityRecord* expectedStageIdentity,
    bool& retained) noexcept {
    retained = false;
    if (stagedPath.empty()) return false;
    if (!expectedStageIdentity || !expectedStageIdentity->valid ||
        !expectedStageIdentity->hasStableFileId) {
        retained = true;
        return false;
    }
    ScopedFileHandle stage(CreateFileW(
        stagedPath.c_str(), DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (stage.value == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        retained = error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
        return false;
    }
    const FileIdentityRecord current = QueryFileHandleIdentity(stage.value);
    if (!SameFileIdentity(*expectedStageIdentity, current)) {
        retained = true;
        return false;
    }
    FILE_DISPOSITION_INFO disposition{TRUE};
    if (!SetFileInformationByHandle(
            stage.value, FileDispositionInfo, &disposition, sizeof(disposition))) {
        retained = true;
        return false;
    }
    return true;
}

void RetainStagePathNoThrow(
    FileCommitPublishResult& result,
    const std::wstring& stagedPath) noexcept {
    try {
        result.stagedPath = stagedPath;
    } catch (...) {
        result.stagedPath.clear();
    }
}

void SetPublishErrorNoThrow(
    FileCommitPublishResult& result,
    const wchar_t* message) noexcept {
    try {
        result.error = message ? message : L"文件提交失败。";
    } catch (...) {
        result.error.clear();
    }
}

void SetWin32PublishErrorNoThrow(
    FileCommitPublishResult& result,
    const wchar_t* prefix,
    DWORD error) noexcept {
    try {
        result.error = Win32ErrorText(prefix, error);
    } catch (...) {
        SetPublishErrorNoThrow(result, L"文件提交失败。");
    }
}

void SetRecoveryPublishErrorNoThrow(FileCommitPublishResult& result) noexcept {
    try {
        result.error = L"目标被其他程序占用，未覆盖该对象。原文件保留于：" +
            result.recoveryPath;
    } catch (...) {
        SetPublishErrorNoThrow(result, L"目标被其他程序占用，原文件恢复副本已保留。");
    }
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
        if (CopyFileW(source.c_str(), sibling.c_str(), TRUE)) {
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
    if (!CopyFileW(source.c_str(), output.c_str(), TRUE)) {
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
    bool preserveTimes,
    const FileIdentityRecord* expectedStageIdentity) {
    FileCommitPublishResult result;
    if (source.empty() || stagedPath.empty() || !expectedIdentity ||
        !expectedIdentity->valid || !expectedIdentity->hasStableFileId) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        if (!stagedPath.empty()) RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"提交前需要稳定的源文件身份。");
        return result;
    }

    // Denying write/delete sharing excludes both existing writers and future
    // path replacement for the entire object-bound transition. Never fall back
    // to a path-based replace if this lock cannot be acquired.
    ScopedFileHandle original(CreateFileW(source.c_str(),
        DELETE | FILE_READ_ATTRIBUTES | READ_CONTROL, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (original.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        bool retained = false;
        TryDeleteExpectedStage(stagedPath, expectedStageIdentity, retained);
        if (retained) RetainStagePathNoThrow(result, stagedPath);
        SetWin32PublishErrorNoThrow(
            result, L"无法锁定源文件进行提交。Windows 错误代码：", result.errorCode);
        return result;
    }
    ScopedFileHandle stage(CreateFileW(stagedPath.c_str(),
        DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | READ_CONTROL | WRITE_DAC,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        RetainStagePathNoThrow(result, stagedPath);
        SetWin32PublishErrorNoThrow(
            result, L"无法锁定本次暂存文件。Windows 错误代码：", result.errorCode);
        return result;
    }
    const auto discardStage = [&]() {
        FILE_DISPOSITION_INFO disposition{TRUE};
        // Delete the held object, never whatever might now resolve at a path.
        if (!SetFileInformationByHandle(stage.value, FileDispositionInfo,
                &disposition, sizeof(disposition))) {
            RetainStagePathNoThrow(result, stagedPath);
        }
    };
    const FileIdentityRecord originalIdentity = QueryFileHandleIdentity(original.value);
    const FileIdentityRecord stageIdentity = QueryFileHandleIdentity(stage.value);
    if (expectedStageIdentity && !SameFileIdentity(*expectedStageIdentity, stageIdentity)) {
        result.errorCode = ERROR_INVALID_DATA;
        RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"暂存路径上的对象已变化，未触碰该对象或源文件。");
        return result;
    }
    if (!SameFileIdentity(*expectedIdentity, originalIdentity) ||
        !stageIdentity.valid || !stageIdentity.hasStableFileId ||
        SameStableFileObject(originalIdentity, stageIdentity) ||
        originalIdentity.volumeSerialNumber != stageIdentity.volumeSerialNumber) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"源文件身份已变化、暂存对象无效或不在同一卷，未提交。";
        discardStage();
        return result;
    }

    BY_HANDLE_FILE_INFORMATION sourceInfo{}, stageInfo{};
    if (!GetFileInformationByHandle(original.value, &sourceInfo) ||
        !GetFileInformationByHandle(stage.value, &stageInfo)) {
        result.errorCode = GetLastError();
        result.error = L"无法读取提交对象属性。";
        discardStage();
        return result;
    }
    // These attributes require filesystem-specific merge semantics. Refuse
    // rather than silently dropping metadata or following a reparse target.
    constexpr DWORD unsupported = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY |
        FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_COMPRESSED | FILE_ATTRIBUTE_READONLY;
    if ((sourceInfo.dwFileAttributes & unsupported) != 0u ||
        (stageInfo.dwFileAttributes & unsupported) != 0u) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"当前对象包含只读、重解析、压缩或加密属性，安全覆盖不支持该文件。";
        discardStage();
        return result;
    }
    WIN32_FIND_STREAM_DATA streamData{};
    HANDLE streamSearch = FindFirstStreamW(source.c_str(), FindStreamInfoStandard, &streamData, 0);
    bool supportedStreams = true;
    if (streamSearch != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(streamData.cStreamName, L"::$DATA") != 0) supportedStreams = false;
        } while (FindNextStreamW(streamSearch, &streamData));
        const DWORD enumerationError = GetLastError();
        FindClose(streamSearch);
        if (enumerationError != ERROR_HANDLE_EOF) supportedStreams = false;
    } else if (GetLastError() != ERROR_HANDLE_EOF) {
        supportedStreams = false;
    }
    if (!supportedStreams) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"源文件包含附加数据流或无法确认其数据流，已保留原文件。";
        discardStage();
        return result;
    }

    // Preserve ordinary DOS attributes by handle as well as permissions/times.
    // Filesystem-specific storage attributes cannot be safely recreated here.
    constexpr DWORD supportedAttributes = FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE |
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
        FILE_ATTRIBUTE_PINNED | FILE_ATTRIBUTE_UNPINNED;
    if ((sourceInfo.dwFileAttributes & ~supportedAttributes) !=
        (stageInfo.dwFileAttributes & ~supportedAttributes)) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"源文件包含尚不支持的存储属性，已保留原文件。";
        discardStage();
        return result;
    }
    FILE_BASIC_INFO preservedAttributes{};
    preservedAttributes.FileAttributes = sourceInfo.dwFileAttributes & supportedAttributes;
    if (!preservedAttributes.FileAttributes) preservedAttributes.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    if (!SetFileInformationByHandle(stage.value, FileBasicInfo,
            &preservedAttributes, sizeof(preservedAttributes))) {
        result.errorCode = GetLastError();
        result.error = L"无法保留源文件属性，未提交。";
        discardStage();
        return result;
    }

    DWORD securityBytes = 0u;
    GetKernelObjectSecurity(original.value, DACL_SECURITY_INFORMATION, nullptr, 0u, &securityBytes);
    std::vector<BYTE> security(securityBytes);
    SECURITY_DESCRIPTOR_CONTROL securityControl{};
    DWORD securityRevision = 0u;
    if (security.empty() || !GetKernelObjectSecurity(original.value, DACL_SECURITY_INFORMATION,
            security.data(), securityBytes, &securityBytes) ||
        !GetSecurityDescriptorControl(security.data(), &securityControl, &securityRevision) ||
        !SetKernelObjectSecurity(stage.value, DACL_SECURITY_INFORMATION |
            ((securityControl & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION :
                UNPROTECTED_DACL_SECURITY_INFORMATION), security.data()) ||
        !SetFileTime(stage.value, &sourceInfo.ftCreationTime,
            preserveTimes ? &sourceInfo.ftLastAccessTime : nullptr,
            preserveTimes ? &sourceInfo.ftLastWriteTime : nullptr)) {
        result.errorCode = GetLastError();
        result.error = L"无法保留源文件访问权限或时间，未提交。";
        discardStage();
        return result;
    }

    DWORD stageSecurityBytes = 0u;
    GetKernelObjectSecurity(stage.value, DACL_SECURITY_INFORMATION, nullptr, 0u, &stageSecurityBytes);
    std::vector<BYTE> verifiedSecurity(stageSecurityBytes);
    SECURITY_DESCRIPTOR_CONTROL verifiedControl{};
    DWORD verifiedRevision = 0u;
    if (verifiedSecurity.empty() || !GetKernelObjectSecurity(stage.value, DACL_SECURITY_INFORMATION,
            verifiedSecurity.data(), stageSecurityBytes, &stageSecurityBytes) ||
        !GetSecurityDescriptorControl(verifiedSecurity.data(), &verifiedControl, &verifiedRevision) ||
        (verifiedControl & SE_DACL_PROTECTED) != (securityControl & SE_DACL_PROTECTED)) {
        result.errorCode = ERROR_INVALID_SECURITY_DESCR;
        SetPublishErrorNoThrow(result, L"Cannot preserve source DACL inheritance protection; source retained.");
        discardStage();
        return result;
    }

    // All result strings needed on success are allocated before moving either
    // object. The old object stays locked at its unique recovery name until
    // the new object is published without replacement.
    const std::wstring destination = std::filesystem::absolute(source).wstring();
    result.committedPath = source;
    static std::atomic<std::uint64_t> replacementSequence{0u};
    DWORD error = ERROR_SUCCESS;
    bool moved = false;
    for (unsigned int attempt = 0u; attempt < 64u; ++attempt) {
        result.recoveryPath = RecycleStagingPath(destination,
            replacementSequence.fetch_add(1u, std::memory_order_relaxed));
        bool renamed = false;
        try {
            renamed = RenameFileHandleWithoutReplacement(original.value, result.recoveryPath, error);
        } catch (...) {
            result.recoveryPath.clear();
            result.errorCode = ERROR_NOT_ENOUGH_MEMORY;
            SetPublishErrorNoThrow(result, L"无法分配源文件恢复路径，未提交。");
            discardStage();
            return result;
        }
        if (renamed) {
            moved = true;
            break;
        }
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) break;
    }
    if (!moved) {
        result.recoveryPath.clear();
        result.errorCode = error;
        result.error = Win32ErrorText(L"无法暂存原文件，未提交。Windows 错误代码：", error);
        discardStage();
        return result;
    }
    bool published = false;
    try {
        published = RenameFileHandleWithoutReplacement(stage.value, destination, error);
    } catch (...) {
        // The old object has already moved.  Keep both the recovery name and
        // the unconsumed stage visible if allocation fails before the second
        // handle-bound rename can be attempted.
        result.errorCode = ERROR_NOT_ENOUGH_MEMORY;
        RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"无法分配新文件发布路径，原文件恢复副本与暂存文件均已保留。");
        return result;
    }
    if (!published) {
        result.errorCode = error;
        DWORD recoveryError = ERROR_SUCCESS;
        bool restored = false;
        try {
            restored = RenameFileHandleWithoutReplacement(original.value, destination, recoveryError);
        } catch (...) {
            result.errorCode = ERROR_NOT_ENOUGH_MEMORY;
            RetainStagePathNoThrow(result, stagedPath);
            SetRecoveryPublishErrorNoThrow(result);
            return result;
        }
        if (restored) {
            result.recoveryPath.clear();
            SetPublishErrorNoThrow(result, L"新文件未能发布，原文件已恢复。");
        } else {
            SetRecoveryPublishErrorNoThrow(result);
        }
        discardStage();
        return result;
    }
    result.committed = true;
    result.committedIdentity = QueryFileHandleIdentity(stage.value);
    FILE_DISPOSITION_INFO disposition{TRUE};
    if (SetFileInformationByHandle(original.value, FileDispositionInfo, &disposition, sizeof(disposition))) {
        result.recoveryPath.clear();
    } else {
        try {
            result.error = L"保存已完成；旧文件恢复副本保留于：" + result.recoveryPath;
        } catch (...) {
            SetPublishErrorNoThrow(result, L"保存已完成；旧文件恢复副本已保留。");
        }
    }
    return result;
}

FileCommitPublishResult FileCommitTransaction::PublishNew(
    const std::wstring& stagedPath,
    const std::wstring& destination,
    const FileIdentityRecord* expectedStageIdentity) {
    FileCommitPublishResult result;
    if (stagedPath.empty() || destination.empty()) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        if (!stagedPath.empty()) RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"提交路径无效。");
        return result;
    }
    ScopedFileHandle stage(CreateFileW(stagedPath.c_str(),
        DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"无法锁定本次暂存对象。");
        return result;
    }
    const auto identity = QueryFileHandleIdentity(stage.value);
    if (expectedStageIdentity && !SameFileIdentity(*expectedStageIdentity, identity)) {
        result.errorCode = ERROR_INVALID_DATA;
        RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"暂存路径上的对象已变化，未触碰该对象或目标。");
        return result;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!identity.valid || !identity.hasStableFileId ||
        !GetFileInformationByHandle(stage.value, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0u) {
        result.errorCode = ERROR_INVALID_DATA;
        RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"暂存对象身份或类型无效，未发布。");
        return result;
    }
    result.committedPath = destination;
    DWORD error = ERROR_SUCCESS;
    bool published = false;
    try {
        published = RenameFileHandleWithoutReplacement(stage.value,
            std::filesystem::absolute(destination).wstring(), error);
    } catch (...) {
        result.errorCode = ERROR_NOT_ENOUGH_MEMORY;
        RetainStagePathNoThrow(result, stagedPath);
        SetPublishErrorNoThrow(result, L"无法分配新文件发布路径，目标未覆盖，暂存文件已保留。");
        return result;
    }
    if (!published) {
        result.errorCode = error;
        FILE_DISPOSITION_INFO disposition{TRUE};
        if (!SetFileInformationByHandle(stage.value, FileDispositionInfo, &disposition, sizeof(disposition)))
            RetainStagePathNoThrow(result, stagedPath);
        result.error = Win32ErrorText(L"无法发布文件，未覆盖目标。Windows 错误代码：", error);
        return result;
    }
    result.committed = true;
    result.committedIdentity = QueryFileHandleIdentity(stage.value);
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
    FileIdentityRecord stagedIdentity{};
    DWORD renameError = ERROR_SUCCESS;
    bool renamed = false;
    try {
        for (unsigned int attempt = 0u; attempt < 64u; ++attempt) {
            stagingPath = RecycleStagingPath(
                source, stagingSequence.fetch_add(1u, std::memory_order_relaxed));
            // Capture the only recovery name before the handle rename. If the
            // rename or a later diagnostic allocation throws, this path remains
            // available to the caller without touching another object.
            result.recoveryPath = stagingPath;
            if (RenameFileHandleWithoutReplacement(sourceHandle.value, stagingPath, renameError)) {
                renamed = true;
                break;
            }
            result.recoveryPath.clear();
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
    if (stagedState == StagedObjectState::Missing ||
        (stagedState == StagedObjectState::DifferentObject && callbackSucceeded)) {
        result.recoveryPath.clear();
        if (callbackSucceeded) {
            result.recycled = true;
            result.errorCode = ERROR_SUCCESS;
            result.error.clear();
            return result;
        }
        if (result.errorCode == ERROR_SUCCESS) result.errorCode = ERROR_FUNCTION_FAILED;
        if (result.error.empty()) result.error = L"回收操作未完成，暂存对象已无法恢复。";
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
    }
    return result;
}

} // namespace fasticc
