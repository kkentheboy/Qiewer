#pragma once

#include "file_identity.h"

#include <functional>
#include <cstdint>
#include <string>
#include <vector>

namespace fasticc {

struct FileCommitBackupAttempt {
    bool fallback = false;
    std::wstring stage;
    unsigned long errorCode = 0ul;
    std::wstring error;
};

struct FileCommitBackupResult {
    std::wstring backupPath;
    // Durable mapping for the checkpoint.  The mapping is flushed before a
    // successful result is returned and is the only recovery authority for a
    // restart-discovered checkpoint.
    std::wstring mappingPath;
    FileIdentityRecord sourceIdentity{};
    // Identity of the independent checkpoint object.  Callers must retain
    // this identity alongside the path; the path alone is not authority to
    // restore or delete a checkpoint after a pathname replacement.
    FileIdentityRecord checkpointIdentity{};
    FileIdentityRecord mappingIdentity{};
    // Diagnostics carry no source paths, SID or ACL contents. Keep earlier
    // sibling failures when a fallback is attempted (including on success).
    std::wstring stage;
    unsigned long errorCode = 0ul;
    std::vector<FileCommitBackupAttempt> attempts;
    std::wstring error;

    bool Succeeded() const noexcept {
        return error.empty() && errorCode == 0ul &&
            !backupPath.empty() && !mappingPath.empty() && sourceIdentity.valid &&
            sourceIdentity.hasStableFileId && checkpointIdentity.valid &&
            checkpointIdentity.hasStableFileId && mappingIdentity.valid &&
            mappingIdentity.hasStableFileId;
    }
};

// Recovery is intentionally a description, not an instruction to replay.  A
// caller must present the captured identity again to RestoreRecoveredCheckpoint
// before any object is published.
enum class FileCommitRecoveryState : std::uint8_t {
    Unknown = 0,
    Prepared,
    OriginalMoved,
    Published,
    Recycled,
    Recovered,
    TargetOccupied,
    SourceMissing,
    IdentityMismatch,
    Legacy,
    Malformed,
};

struct FileCommitRecoveryRecord {
    std::wstring originalPath;
    std::wstring recoveryPath;
    std::wstring preparedPath;
    std::wstring journalPath;
    std::wstring mappingPath;

    // `identity` is the identity named by the record for the object whose
    // recovery is being described.  More specific fields retain each
    // independently captured identity for callers that need to explain a
    // phase transition.
    FileIdentityRecord identity{};
    FileIdentityRecord originalIdentity{};
    FileIdentityRecord recoveryIdentity{};
    FileIdentityRecord preparedIdentity{};
    FileIdentityRecord checkpointIdentity{};
    FileIdentityRecord sourceIdentity{};
    FileIdentityRecord mappingIdentity{};
    FileIdentityRecord journalIdentity{};

    FileCommitRecoveryState state = FileCommitRecoveryState::Unknown;
    std::uint32_t version = 0u;
    std::wstring stage;
    std::wstring diagnostic;
    bool hasJournal = false;
    bool hasMapping = false;
    bool legacy = false;
    // Background journal inspection proved FILE/PATH_NOT_FOUND at the source.
    // Invalid/inaccessible identity alone is not proof of a missing original.
    bool originalPathMissing = false;
};

struct FileCommitPublishResult {
    bool committed = false;
    // The no-overwrite rename succeeded, but the post-rename handle identity
    // could not be confirmed. The destination is therefore already occupied
    // by this publication, while the caller must not treat the result as a
    // clean success or retry it automatically.
    bool publicationUnknown = false;
    // Durable recovery object when the publication or cleanup was uncertain.
    // A post-rename identity ambiguity is represented by publicationUnknown
    // and committedPath instead; the final destination is never a recovery
    // cleanup path.
    std::wstring recoveryPath;
    std::wstring stage;
    unsigned long errorCode = 0ul;
    std::wstring committedPath;
    // Nonempty when the supplied stage could not be consumed or safely cleaned.
    // Callers must compare their own expected stage identity before cleanup;
    // this field is never permission to delete the path by name.
    std::wstring stagedPath;
    FileIdentityRecord committedIdentity{};
    // Same protected staged object after transaction-owned metadata changes.
    // Failure cleanup may use this version only when recoveryPath is empty
    // and publicationUnknown is false;
    // a freshly queried mutable pathname is never cleanup authority.
    FileIdentityRecord retainedStagedIdentity{};
    std::wstring error;
};

struct FileCommitRecycleResult {
    bool recycled = false;
    unsigned long errorCode = 0ul;
    std::wstring recoveryPath;
    // Native Shell recycle evidence.  A nonempty source-path disappearance is
    // never sufficient: callers may only treat the operation as recycled when
    // PostDeleteItem reported success and supplied a newly-created recycle
    // item.  The HRESULTs and display name are diagnostics for that evidence;
    // the display name is not an authority for restore or cleanup.
    bool nativePostDeleteCalled = false;
    bool nativeNewlyCreated = false;
    unsigned long nativePostDeleteHr = 0x8000FFFFul;
    unsigned long nativePerformOperationsHr = 0x8000FFFFul;
    bool nativeOperationsAborted = false;
    std::wstring nativeRecycleItemDisplayName;
    // A copy of the exact PIDL returned by PostDeleteItem.  It is result data
    // only: no COM/Shell ownership is retained and callers must not treat the
    // bytes as a substitute for the callback's success evidence.
    std::vector<unsigned char> nativeRecycleItemIdList;
    // Exact filesystem object returned by PostDeleteItem, when it still has
    // the approved source's stable identity and content version. Close may
    // retire an independent Undo checkpoint only while this version survives.
    std::wstring nativeRecycleFilePath;
    FileIdentityRecord nativeRecycleFileIdentity{};
    std::wstring error;
};

struct FileCommitNativeRecycleItem {
    std::wstring originalPath;
    FileIdentityRecord originalIdentity{};
    std::vector<unsigned char> recycleItemIdList;
    std::wstring recycleFilePath;
    FileIdentityRecord recycleIdentity{};
    std::wstring recycleDisplayName;
};

struct FileCommitNativeRestoreResult {
    bool restored = false;
    bool unconfirmed = false;
    bool cancelled = false;
    unsigned long errorCode = 0ul;
    std::wstring restoredPath;
    FileIdentityRecord restoredIdentity{};
    std::wstring error;
};

class FileCommitTransaction final {
public:
    using RecoverableRecycleCallback = std::function<bool(const std::wstring& stagingPath)>;

    static FileCommitBackupResult CreateUndoCheckpoint(
        const std::wstring& source,
        const std::wstring& fallbackUndoRoot,
        const FileIdentityRecord* expectedIdentity = nullptr,
        const std::function<bool()>& shouldCancel = {});

    // Delete only the checkpoint object represented by expectedCheckpoint.
    // A path without its captured identity is never sufficient authority.
    static bool DeleteUndoCheckpoint(
        const std::wstring& backup,
        const FileIdentityRecord& expectedCheckpoint) noexcept;

    // Normal session close may retire an accepted in-place commit's Undo copy.
    // Keep its committed output protected against writes/deletes during cleanup;
    // a missing, changed or busy output preserves the recovery checkpoint.
    static bool RetireCommittedUndoCheckpoint(
        const std::wstring& backup,
        const FileIdentityRecord& expectedCheckpoint,
        const std::wstring& committedPath,
        const FileIdentityRecord& expectedCommitted) noexcept;

    // Split removal has multiple committed outputs. Keep every captured output
    // protected while consuming its session-only checkpoint at normal close.
    static bool RetireCommittedUndoCheckpoint(
        const std::wstring& backup,
        const FileIdentityRecord& expectedCheckpoint,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>& committedOutputs) noexcept;

    // An exact expectedStaged identity authorizes preservation of a matching
    // owner's source DACL on that held stage. Unbound stages remain strict;
    // owner changes, unsupported metadata and post-copy mismatches are refused.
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
        const std::wstring& destination,
        const FileIdentityRecord& expectedCheckpoint);

    // Read-only startup inspection.  This scans only `directory` and its
    // direct .qiewer_undo child; it never replays, deletes, or overwrites.
    // An absent optional directory has no records; other access/scan failures
    // remain diagnostics alongside malformed and genuine recovery artifacts.
    static std::vector<FileCommitRecoveryRecord> DiscoverRecovery(
        const std::wstring& directory);

    // Explicit, identity-bound recovery of one discovered checkpoint or V2
    // replace/recycle journal.  The destination must be absent, the protected
    // record must still describe the same object/version, and only that
    // record's own mapping/journal is eligible for cleanup.  The recovery
    // object itself remains available for a separate identity-bound decision.
    static FileCommitPublishResult RestoreRecoveredCheckpoint(
        const FileCommitRecoveryRecord& record,
        const FileIdentityRecord& expectedCheckpoint);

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

    // Recycle the currently authorized object at its original path through
    // the Windows Shell.  The source is never renamed to a private staging
    // path, so native Recycle Bin metadata can retain the original name and
    // directory.  The expected identity is checked before Shell admission and
    // again from PreDeleteItem; this is a preflight plus callback check, not an
    // atomic compare-and-swap and it cannot promise a zero-width pathname race
    // across Shell's own dispatch.  A changed/replaced source is rejected
    // rather than silently recycling the current pathname occupant.  No
    // permanent delete or private-trash fallback is performed.  Cancellation
    // and all incomplete/ambiguous Shell results remain the caller's
    // Undo/recovery responsibility.  If the caller is already MTA, the
    // implementation uses one joined STA worker for this call only; it does
    // not change or uninitialize the caller's COM apartment.
    static FileCommitRecycleResult RecycleNativeSource(
        const std::wstring& source,
        const FileIdentityRecord* expectedIdentity,
        HWND owner = nullptr,
        const std::function<bool()>& shouldCancel = {});

    // Restore one exact file previously recycled to Windows Recycle Bin back to
    // its originalPath without overwriting any existing occupant. Verifies
    // parent folder existence, occupied-slot absence, recycle-item identity and
    // Recycle Bin namespace display names before invoking the Shell "undelete"
    // verb, then waits cleanly for the restored file to satisfy identity checks.
    static FileCommitNativeRestoreResult RestoreNativeRecycledSource(
        const FileCommitNativeRecycleItem& item,
        HWND owner = nullptr,
        const std::function<bool()>& shouldCancel = {});

    using ControlledRestoreInvokeHook = std::function<unsigned long(
        const FileCommitNativeRecycleItem& item,
        const std::function<bool()>& shouldCancel)>;

    // Controlled test entry active only under QIEWER_CONTROLLED_GUI_TEST=1 so
    // automated tests verify validation, preflight, race-conflict refusal,
    // polling, cancellation and identity confirmation without touching the real
    // Windows Recycle Bin.
    static FileCommitNativeRestoreResult RestoreNativeRecycledSourceForControlledTest(
        const FileCommitNativeRecycleItem& item,
        const ControlledRestoreInvokeHook& controlledInvokeHook,
        const std::function<bool()>& shouldCancel = {});
};

} // namespace fasticc
