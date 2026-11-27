#pragma once

#include "file_identity.h"
#include "save_policy.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

enum class EditCommitWriteMode {
    OverwriteOriginal,
    SaveCopy
};

enum class EditCommitExitPolicy {
    StayInWorkspace,
    ExitOnSuccess
};

enum class EditCommitUndoPolicy {
    None,
    InstallDiskBoundary
};

enum class EditCommitOverwriteRule {
    RequireSafeOverwrite,
    AllowCopyFallback
};

enum class EditCommitPresentation {
    Interactive,
    OneShot
};

enum class EditCommitPostActionKind {
    None,
    OpenExternalEditor,
    DeleteSource,
    Navigate,
    CloseWindow
};

struct EditCommitPostAction {
    EditCommitPostActionKind kind = EditCommitPostActionKind::None;
    std::wstring path;
    std::int64_t index = -1;
    // DeleteSource also carries the browse/image-load generation observed at
    // request time.  It is a read-only currentness token; the load owner still
    // decides whether the generation remains current.
    std::uint64_t sourceViewGeneration = 0u;
    // DeleteSource carries the immutable source set captured when the action
    // was requested.  The first member is the logical source in `path`; any
    // remaining members are its already-paired companions.  An output path or
    // a later directory scan must never replace this evidence.
    std::vector<std::pair<std::wstring, FileIdentityRecord>> deleteSourceMembers;
};

struct ViewerSaveRequest {
    bool notifyUser = true;
    EditCommitPostAction postAction{};
};

class CommitPostActionAuthority {
public:
    std::uint64_t Begin() noexcept;
    // Reserve an ID without replacing the live action; activate only after
    // the corresponding save has acquired queue ownership.
    std::uint64_t Reserve() noexcept;
    void Activate(std::uint64_t id) noexcept { if (id != 0u) activeId_ = id; }
    void Cancel() noexcept { activeId_ = 0u; }
    bool Matches(std::uint64_t id) const noexcept {
        return id != 0u && id == activeId_;
    }
    void Complete(std::uint64_t id) noexcept {
        if (Matches(id)) activeId_ = 0u;
    }
    bool Active() const noexcept { return activeId_ != 0u; }

private:
    std::uint64_t nextId_ = 0u;
    std::uint64_t activeId_ = 0u;
};

struct EditCommitRequest {
    EditCommitWriteMode writeMode = EditCommitWriteMode::OverwriteOriginal;
    EditCommitExitPolicy exitPolicy = EditCommitExitPolicy::StayInWorkspace;
    EditCommitUndoPolicy undoPolicy = EditCommitUndoPolicy::None;
    EditCommitOverwriteRule overwriteRule = EditCommitOverwriteRule::RequireSafeOverwrite;
    EditCommitPresentation presentation = EditCommitPresentation::Interactive;
    EditCommitPostAction postAction{};
    SaveCopyOptions copyOptions{};
    bool notifyUser = true;

    static EditCommitRequest InteractiveSave() noexcept;
    static EditCommitRequest SaveCopy() noexcept;
    static EditCommitRequest OneShotOverwrite() noexcept;
};

struct SourceRevisionToken {
    std::wstring sourcePath;
    FileIdentityRecord sourceIdentity{};
    std::uint64_t sessionRevision = 0u;
    std::uint64_t submissionGeneration = 0u;

    bool Valid() const noexcept {
        return !sourcePath.empty() && sourceIdentity.valid && submissionGeneration != 0u;
    }

    bool MatchesSubmission(
        std::uint64_t generation,
        std::uint64_t revision,
        const std::wstring& path) const noexcept {
        return Valid() && generation == submissionGeneration &&
            revision == sessionRevision && path == sourcePath;
    }

    bool MatchesFile(
        const std::wstring& path,
        const FileIdentityRecord& identity) const noexcept {
        return Valid() && identity.valid && path == sourcePath &&
            SameFileIdentity(sourceIdentity, identity);
    }
};

struct EditCommitTicket {
    std::uint64_t id = 0u;
    EditCommitRequest request{};
    SourceRevisionToken source{};

    bool Valid() const noexcept { return id != 0u && source.Valid(); }
};

struct DeleteSourcePostActionResolution {
    bool valid = false;
    bool usedCommittedIdentity = false;
    std::vector<std::pair<std::wstring, FileIdentityRecord>> members;

    bool Valid() const noexcept { return valid && !members.empty(); }
};

// Resolve a DeleteSource action against the source captured by an asynchronous
// save.  `sourcePath` is the result's original source path and `outputPath` is
// the published output, if any.  A copy output never participates in target
// selection.  For an in-place commit, the transaction's trusted committed
// identity replaces only the captured primary member; a mutable pathname is
// never used to manufacture that identity.
DeleteSourcePostActionResolution ResolveDeleteSourcePostAction(
    const EditCommitPostAction& action,
    const SourceRevisionToken& originalSource,
    const std::wstring& sourcePath,
    const std::wstring& outputPath,
    const FileIdentityRecord* committedIdentity = nullptr);

// Single authority for EditWorkspace disk-commit intent/lifecycle.  Rendering and
// physical file publication remain owned by RecipeSaveRuntime/ViewerApp for this
// migration, but feature/UI entry points no longer compose save/exit/disk-undo
// behavior from independent booleans or side-channel flags.
class EditCommitCoordinator {
public:
    EditCommitTicket Begin(
        const EditCommitRequest& request,
        std::wstring sourcePath,
        FileIdentityRecord sourceIdentity,
        std::uint64_t sessionRevision,
        std::uint64_t submissionGeneration);

    // Prepare a ticket without superseding an already admitted commit.
    EditCommitTicket Prepare(
        const EditCommitRequest& request,
        std::wstring sourcePath,
        FileIdentityRecord sourceIdentity,
        std::uint64_t sessionRevision,
        std::uint64_t submissionGeneration);
    void PublishPrepared(EditCommitTicket&& ticket) noexcept;

    bool Active() const noexcept { return active_.Valid(); }
    const EditCommitTicket& ActiveTicket() const noexcept { return active_; }
    const EditCommitRequest& ActiveRequest() const noexcept { return active_.request; }

    bool Matches(
        std::uint64_t commitId,
        std::uint64_t submissionGeneration,
        std::uint64_t sessionRevision,
        const std::wstring& sourcePath,
        const FileIdentityRecord& sourceIdentity) const noexcept;

    void RequestUndoAfterCommit() noexcept { undoRequested_ = Active(); }
    bool UndoRequested() const noexcept { return Active() && undoRequested_; }

    void MarkDiskUndoBoundaryInstalled() noexcept;
    bool DiskUndoBoundaryInstalled() const noexcept {
        return Active() && diskUndoBoundaryInstalled_;
    }
    bool ShouldRunUndoAfterWorkspaceExit() const noexcept {
        return Active() && undoRequested_ && diskUndoBoundaryInstalled_;
    }

    void Reset() noexcept;

private:
    std::uint64_t nextId_ = 1u;
    EditCommitTicket active_{};
    bool undoRequested_ = false;
    bool diskUndoBoundaryInstalled_ = false;
};

} // namespace fasticc
