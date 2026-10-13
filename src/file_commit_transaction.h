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
        bool preserveTimes);

    static FileCommitPublishResult PublishNew(
        const std::wstring& stagedPath,
        const std::wstring& destination);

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
