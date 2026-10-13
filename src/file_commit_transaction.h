#pragma once

#include "file_identity.h"

#include <functional>
#include <string>

namespace fasticc {

struct FileCommitBackupResult {
    std::wstring backupPath;
    FileIdentityRecord sourceIdentity{};
    std::wstring error;

    bool Succeeded() const noexcept {
        return !backupPath.empty() && sourceIdentity.valid;
    }
};

struct FileCommitPublishResult {
    bool committed = false;
    // Durable recovery object when the publication or cleanup was uncertain.
    std::wstring recoveryPath;
    unsigned long errorCode = 0ul;
    std::wstring committedPath;
    FileIdentityRecord committedIdentity{};
    std::wstring error;
};

struct FileCommitRecycleResult {
    bool recycled = false;
    unsigned long errorCode = 0ul;
    std::wstring recoveryPath;
    std::wstring error;
};

class FileCommitTransaction final {
public:
    using RecoverableRecycleCallback = std::function<bool(const std::wstring& stagingPath)>;

    static FileCommitBackupResult CreateUndoCheckpoint(
        const std::wstring& source,
        const std::wstring& fallbackUndoRoot,
        const FileIdentityRecord* expectedIdentity = nullptr);

    static void DeleteUndoCheckpoint(const std::wstring& backup) noexcept;

    static FileCommitPublishResult ReplaceSource(
        const std::wstring& source,
        const std::wstring& stagedPath,
        const FileIdentityRecord* expectedIdentity,
        bool preserveTimes,
        const FileIdentityRecord* expectedStaged = nullptr);

    static FileCommitPublishResult PublishNew(
        const std::wstring& stagedPath,
        const std::wstring& destination,
        const FileIdentityRecord* expectedStaged = nullptr);

    // Copy from a protected, stable source handle into a new sibling on the
    // destination volume, then rename the owned staged object without overwrite.
    // No source/backup is consumed even when publication fails.
    static FileCommitPublishResult RestoreCheckpointNew(
        const std::wstring& checkpoint,
        const std::wstring& destination);

    // Delete the actual expected file object while holding a DELETE handle.
    // A pathname occupied by another file is never an authorization to delete.
    static bool DeleteOwnedFile(
        const std::wstring& path,
        const FileIdentityRecord& expectedIdentity) noexcept;

    // Move the exact file object identified by expectedIdentity to a private
    // sibling staging path, then let the caller hand that path to its
    // recoverable recycle implementation. The callback runs after the staging
    // handle is closed and receives only the staging path. A failed callback
    // is recovered by reopening and identity-checking that same staged object,
    // then renaming it back without replacing a third-party file.
    static FileCommitRecycleResult RecycleSource(
        const std::wstring& source,
        const FileIdentityRecord* expectedIdentity,
        const RecoverableRecycleCallback& recoverableRecycleCallback);
};

} // namespace fasticc
