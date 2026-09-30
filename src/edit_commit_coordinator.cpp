#include "edit_commit_coordinator.h"

#include <utility>

namespace fasticc {

std::uint64_t CommitPostActionAuthority::Begin() noexcept {
    ++nextId_;
    if (nextId_ == 0u) ++nextId_;
    activeId_ = nextId_;
    return activeId_;
}

EditCommitRequest EditCommitRequest::InteractiveSave() noexcept {
    EditCommitRequest request;
    request.writeMode = EditCommitWriteMode::OverwriteOriginal;
    request.exitPolicy = EditCommitExitPolicy::ExitOnSuccess;
    request.undoPolicy = EditCommitUndoPolicy::InstallDiskBoundary;
    request.overwriteRule = EditCommitOverwriteRule::RequireSafeOverwrite;
    request.presentation = EditCommitPresentation::Interactive;
    request.notifyUser = true;
    return request;
}

EditCommitRequest EditCommitRequest::SaveCopy() noexcept {
    EditCommitRequest request;
    request.writeMode = EditCommitWriteMode::SaveCopy;
    request.exitPolicy = EditCommitExitPolicy::StayInWorkspace;
    request.undoPolicy = EditCommitUndoPolicy::None;
    request.overwriteRule = EditCommitOverwriteRule::AllowCopyFallback;
    request.presentation = EditCommitPresentation::Interactive;
    request.notifyUser = true;
    return request;
}

EditCommitRequest EditCommitRequest::OneShotOverwrite() noexcept {
    EditCommitRequest request = InteractiveSave();
    request.presentation = EditCommitPresentation::OneShot;
    return request;
}

EditCommitTicket EditCommitCoordinator::Begin(
    const EditCommitRequest& request,
    std::wstring sourcePath,
    FileIdentityRecord sourceIdentity,
    std::uint64_t sessionRevision,
    std::uint64_t submissionGeneration) {
    Reset();
    if (sourcePath.empty() || !sourceIdentity.valid || submissionGeneration == 0u) {
        return {};
    }
    if (nextId_ == 0u) nextId_ = 1u;
    active_.id = nextId_++;
    active_.request = request;
    active_.source.sourcePath = std::move(sourcePath);
    active_.source.sourceIdentity = std::move(sourceIdentity);
    active_.source.sessionRevision = sessionRevision;
    active_.source.submissionGeneration = submissionGeneration;
    return active_;
}

bool EditCommitCoordinator::Matches(
    std::uint64_t commitId,
    std::uint64_t submissionGeneration,
    std::uint64_t sessionRevision,
    const std::wstring& sourcePath,
    const FileIdentityRecord& sourceIdentity) const noexcept {
    if (!Active() || commitId == 0u || active_.id != commitId) return false;
    if (active_.source.submissionGeneration != submissionGeneration ||
        active_.source.sessionRevision != sessionRevision ||
        active_.source.sourcePath != sourcePath) {
        return false;
    }
    if (active_.source.sourceIdentity.valid && sourceIdentity.valid &&
        !SameFileIdentity(active_.source.sourceIdentity, sourceIdentity)) {
        return false;
    }
    return true;
}

void EditCommitCoordinator::MarkDiskUndoBoundaryInstalled() noexcept {
    if (Active()) diskUndoBoundaryInstalled_ = true;
}

void EditCommitCoordinator::Reset() noexcept {
    active_ = {};
    undoRequested_ = false;
    diskUndoBoundaryInstalled_ = false;
}

} // namespace fasticc
