#pragma once

#include "file_identity.h"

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

class FileCommitTransaction final {
public:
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
};

} // namespace fasticc
